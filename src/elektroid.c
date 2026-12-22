/*
 *   elektroid.c
 *   Copyright (C) 2019 David García Goñi <dagargo@gmail.com>
 *
 *   This file is part of Elektroid.
 *
 *   Elektroid is free software: you can redistribute it and/or modify
 *   it under the terms of the GNU General Public License as published by
 *   the Free Software Foundation, either version 3 of the License, or
 *   (at your option) any later version.
 *
 *   Elektroid is distributed in the hope that it will be useful,
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *   GNU General Public License for more details.
 *
 *   You should have received a copy of the GNU General Public License
 *   along with Elektroid. If not, see <http://www.gnu.org/licenses/>.
 */

#include <limits.h>
#include <locale.h>
#include <gtk/gtk.h>
#if defined(__linux__)
#include <glib-unix.h>
#endif
#include <glib/gi18n.h>
#include <glib/gprintf.h>
#include "browser.h"
#include "connectors/system.h"
#include "editor.h"
#include "local.h"
#include "name_window.h"
#include "notifier.h"
#include "preferences.h"
#include "preferences_window.h"
#include "progress_window.h"
#include "regconn.h"
#include "regma.h"
#include "regpref.h"
#include "sample.h"
#include "tasks.h"
#include "utils.h"

#define BACKEND_PLAYING "\u23f5"
#define BACKEND_STOPPED "\u23f9"

enum device_list_store_columns
{
  DEVICES_LIST_STORE_TYPE_FIELD,
  DEVICES_LIST_STORE_ID_FIELD,
  DEVICES_LIST_STORE_NAME_FIELD,
  DEVICES_LIST_STORE_CONNECTOR_NAME_FIELD
};

enum fs_list_store_columns
{
  FS_LIST_STORE_ID_FIELD,
  FS_LIST_STORE_ICON_FIELD,
  FS_LIST_STORE_NAME_FIELD
};

struct elektroid_set_device_data
{
  struct backend_device backend_device;
  struct controllable controllable;
  gint err;
};

struct common_ask_user_data
{
  struct controllable *controllable;
  GMainLoop *loop;
  const gchar *msg;
  GtkWidget *dialog;
};

static gpointer elektroid_upload_task_runner (gpointer);
static gpointer elektroid_download_task_runner (gpointer);
static void elektroid_update_progress (struct task_control *);

void autosampler_destroy ();
void autosampler_init (GtkBuilder * builder);
void microbrute_destroy ();
void microbrute_init ();

static gchar *local_dir;

extern struct maction_context maction_context;

#define BACKEND (remote_browser.backend)

GtkWindow *main_window;
static GtkAboutDialog *about_dialog;
static GtkPopover *main_popover;
static GtkWidget *show_remote_button;
static GtkWidget *preferences_button;
static GtkWidget *about_button;
static GtkWidget *local_name_entry;
static GtkWidget *local_box;
static GtkWidget *remote_box;
static GtkWidget *local_side;
static GtkWidget *remote_side;
static GtkWidget *tasks_box;
static GtkLabel *backend_status_label;
static GtkLabel *host_audio_status_label;
static GtkLabel *host_midi_status_label;
static GtkListStore *devices_list_store;
static GtkWidget *devices_combo;
static GtkListStore *fs_list_store;
static GtkWidget *fs_combo;
static GtkWidget *editor_box;

void
elektroid_combo_box_set_value (GtkComboBox *object, guint value)
{
  guint v;
  gint index = 0;
  GtkTreeIter iter;
  gboolean found = FALSE;

  GtkTreeModel *model = gtk_combo_box_get_model (object);
  gboolean valid = gtk_tree_model_get_iter_first (model, &iter);

  while (valid)
    {
      gtk_tree_model_get (model, &iter, 1, &v, -1);
      if (v == value)
	{
	  found = TRUE;
	  break;

	}
      valid = gtk_tree_model_iter_next (model, &iter);
      index += 1;
    }

  if (found)
    {
      gtk_combo_box_set_active (object, index);
    }
}

guint
elektroid_combo_box_get_value (GtkComboBox *combo)
{
  guint value;
  GtkTreeIter iter;
  GtkTreeModel *model;

  model = gtk_combo_box_get_model (combo);
  gtk_combo_box_get_active_iter (combo, &iter);
  gtk_tree_model_get (model, &iter, 1, &value, -1);

  return value;
}

static void
elektroid_show_error_msg_response (GtkDialog *dialog, gint response_id,
				   gpointer user_data)
{
  gtk_widget_destroy (GTK_WIDGET (dialog));
}

void
elektroid_show_error_msg (const char *format, ...)
{
  gchar *msg;
  va_list args;
  GtkWidget *dialog;

  va_start (args, format);
  g_vasprintf (&msg, format, args);
  dialog = gtk_message_dialog_new (main_window, GTK_DIALOG_MODAL,
				   GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
				   "%s", msg);
  gtk_dialog_set_default_response (GTK_DIALOG (dialog), GTK_RESPONSE_ACCEPT);
  g_signal_connect (dialog, "response",
		    G_CALLBACK (elektroid_show_error_msg_response), NULL);
  gtk_widget_set_visible (dialog, TRUE);

  g_free (msg);
  va_end (args);
}

static void
elektroid_ask_user_to_continue_response (GtkDialog *dialog, gint response_id,
					 gpointer user_data)
{
  struct common_ask_user_data *data = user_data;
  controllable_set_active (data->controllable,
			   response_id == GTK_RESPONSE_ACCEPT);
  gtk_widget_destroy (data->dialog);
  g_main_loop_quit (data->loop);
}

gboolean
elektroid_ask_user_to_continue_show (gpointer user_data)
{
  struct common_ask_user_data *data = user_data;

  data->dialog = gtk_message_dialog_new (main_window, GTK_DIALOG_MODAL,
					 GTK_MESSAGE_WARNING,
					 GTK_BUTTONS_NONE, "%s", data->msg);
  gtk_dialog_add_buttons (GTK_DIALOG (data->dialog), _("_Cancel"),
			  GTK_RESPONSE_CANCEL, _("_Continue"),
			  GTK_RESPONSE_ACCEPT, NULL);
  gtk_dialog_set_default_response (GTK_DIALOG (data->dialog),
				   GTK_RESPONSE_CANCEL);
  g_signal_connect (data->dialog, "response",
		    G_CALLBACK (elektroid_ask_user_to_continue_response),
		    data);
  gtk_widget_set_visible (data->dialog, TRUE);

  return FALSE;
}

//This function needs to block the GUI. As the blocking dialogs have been removed from GTK4, this needs to be implemented.

gboolean
elektroid_ask_user_to_continue (const gchar *msg,
				struct controllable *controllable)
{
  struct common_ask_user_data data;

  data.controllable = controllable;
  data.loop = g_main_loop_new (NULL, FALSE);
  data.msg = msg;

  g_idle_add (elektroid_ask_user_to_continue_show, &data);

  g_main_loop_run (data.loop);

  g_main_loop_unref (data.loop);

  return controllable_is_active (controllable);
}

static void
elektroid_add_device_to_list (struct backend_device *device,
			      const gchar *connector_name)
{
  gchar name[LABEL_MAX];
  if (connector_name)
    {
      g_snprintf (name, LABEL_MAX, "[%s] %s", connector_name, device->name);
    }
  else
    {
      g_snprintf (name, LABEL_MAX, "%s", device->name);
    }
  gtk_list_store_insert_with_values (devices_list_store, NULL, -1,
				     DEVICES_LIST_STORE_TYPE_FIELD,
				     device->type,
				     DEVICES_LIST_STORE_ID_FIELD,
				     device->id,
				     DEVICES_LIST_STORE_NAME_FIELD,
				     name,
				     DEVICES_LIST_STORE_CONNECTOR_NAME_FIELD,
				     connector_name, -1);
}

static void
elektroid_load_devices (gboolean auto_select)
{
  gint device_index;
  GArray *devices = backend_get_devices ();
  struct backend_device device;

  debug_print (1, "Loading devices...");

  if (editor_get_browser () == &remote_browser)
    {
      editor_reset (NULL);
    }

  gtk_list_store_clear (fs_list_store);
  gtk_list_store_clear (devices_list_store);

  // Devices
  for (guint i = 0; i < devices->len; i++)
    {
      device = g_array_index (devices, struct backend_device, i);
      elektroid_add_device_to_list (&device, NULL);
    }

  // Entries for the cartesian product of no-handshake connectors and MIDI devices
  for (GSList * c = connectors; c != NULL; c = c->next)
    {
      const struct connector *connector = c->data;
      if (connector->type == CONNECTOR_TYPE_MIDI_NO_HANDSHAKE)
	{
	  for (guint i = 0; i < devices->len; i++)
	    {
	      device = g_array_index (devices, struct backend_device, i);
	      if (device.type == BE_TYPE_MIDI)
		{
		  elektroid_add_device_to_list (&device, connector->name);
		}
	    }
	}
    }

  device_index = auto_select && devices->len == 1 ? 0 : -1;
  g_array_free (devices, TRUE);

  debug_print (1, "Selecting device %d...", device_index);
  gtk_combo_box_set_active (GTK_COMBO_BOX (devices_combo), device_index);
  if (device_index == -1)
    {
      browser_update_fs_options (&local_browser);
      browser_set_reload_item_in_editor (&local_browser, FALSE);
      browser_load_dir (&local_browser);
      browser_set_reload_item_in_editor (&local_browser, TRUE);
    }
}

void
elektroid_update_audio_status (gboolean status)
{
  gchar msg[LABEL_MAX];
  if (status)
    {
      snprintf (msg, LABEL_MAX, "%s: %s %s, %.5g kHz %s %s", _("Audio"),
		audio_name (), audio_version (), audio.rate / 1000.f,
		preferences_get_boolean (PREF_KEY_AUDIO_USE_FLOAT) ?
		SF_FORMAT_FLOAT_STR : SF_FORMAT_PCM_16_STR, BACKEND_PLAYING);
    }
  else
    {
      snprintf (msg, LABEL_MAX, "%s: %s %s %s", _("Audio"), audio_name (),
		audio_version (), BACKEND_STOPPED);
    }
  gtk_label_set_text (host_audio_status_label, msg);
}

static void
elektroid_update_midi_status ()
{
  gchar msg[LABEL_MAX];
  const gchar *v = BACKEND->type == BE_TYPE_MIDI ? BACKEND_PLAYING :
    BACKEND_STOPPED;
  snprintf (msg, LABEL_MAX, "MIDI: %s %s", backend_name (), v);
  gtk_label_set_text (host_midi_status_label, msg);
}

static void
elektroid_update_backend_status ()
{
  gchar *status;
  gchar *statfss_str;
  struct backend_storage_stats statfs;
  GString *statfss;

  if (backend_check (BACKEND))
    {
      statfss = g_string_new (NULL);
      if (BACKEND->get_storage_stats)
	{
	  for (guint i = 1; i < G_MAXUINT8; i <<= 1)
	    {
	      gint v = BACKEND->get_storage_stats (BACKEND, i, &statfs,
						   remote_browser.dir);
	      if (v >= 0)
		{
		  g_string_append_printf (statfss, " %s %.2f%%", statfs.name,
					  backend_get_storage_stats_percent
					  (&statfs));
		}

	      if (!v)
		{
		  break;
		}
	    }
	}

      statfss_str = g_string_free (statfss, FALSE);

      if (strlen (BACKEND->name))
	{
	  GString *str = g_string_new (BACKEND->name);
	  if (*BACKEND->version)
	    {
	      g_string_append_printf (str, " %s", BACKEND->version);
	    }
	  if (*BACKEND->description)
	    {
	      g_string_append_printf (str, " (%s)", BACKEND->description);
	    }
	  g_string_append (str, statfss_str);
	  status = g_string_free (str, FALSE);
	}
      else
	{
	  status = g_strdup ("");
	}
      gtk_label_set_text (backend_status_label, status);
      g_free (status);
      g_free (statfss_str);
    }
  else
    {
      gtk_label_set_text (backend_status_label, _("Not connected"));
    }
}

static gboolean
elektroid_check_backend_int (gboolean startup)
{
  gboolean connected = backend_check (BACKEND);
  guint fss = g_slist_length (BACKEND->fs_ops);

  gtk_widget_set_sensitive (remote_box, connected && fss);

  if (!connected)
    {
      //The device might have been lost while there were tasks.
      tasks_cancel_all (NULL, NULL);
      browser_reset (&remote_browser);
      elektroid_load_devices (startup);
    }

  elektroid_update_backend_status ();

  return connected;
}

gboolean
elektroid_check_backend ()
{
  return elektroid_check_backend_int (FALSE);
}

static void
elektroid_cancel_all_tasks_and_wait ()
{
  tasks_cancel_all (NULL, &tasks);
  //In this case, waiting can not be avoided as the user has canceled the operation.
  tasks_stop_thread ();
}

static void
elektroid_refresh_devices_int (gboolean startup)
{
  if (backend_check (BACKEND))
    {
      elektroid_cancel_all_tasks_and_wait ();
      browser_reset (&remote_browser);	//This stops the thread using the backend.
      backend_destroy (BACKEND);
      maction_menu_clear (&maction_context);
    }
  elektroid_check_backend_int (startup);	//This triggers the actual devices refresh if there is no backend
}

void
elektroid_refresh_devices ()
{
  elektroid_refresh_devices_int (FALSE);
}

static void
elektroid_refresh_devices_clicked (GtkWidget *widget, gpointer data)
{
  elektroid_refresh_devices_int (FALSE);
}

static void
elektroid_show_remote (gboolean active)
{
  elektroid_refresh_devices_int (TRUE);
  gtk_widget_set_visible (local_name_entry, active);
  gtk_widget_set_visible (remote_side, active);
  gtk_widget_set_margin_end (local_side, active ? 6 : 0);
  gtk_widget_set_visible (tasks_box, active);
}

static void
elektroid_show_remote_clicked (GtkWidget *object, gpointer data)
{
  gboolean active;

  g_object_get (G_OBJECT (show_remote_button), "active", &active, NULL);
  active = !active;
  preferences_set_boolean (PREF_KEY_SHOW_REMOTE, active);
  g_object_set (G_OBJECT (show_remote_button), "active", active, NULL);

  gtk_widget_hide (GTK_WIDGET (main_popover));

  elektroid_show_remote (active);
}

static void
elektroid_open_preferences (GtkWidget *object, gpointer data)
{
  preferences_window_open ();
}

static void
elektroid_show_about (GtkWidget *object, gpointer data)
{
  gtk_dialog_run (GTK_DIALOG (about_dialog));
  gtk_widget_hide (GTK_WIDGET (about_dialog));
}

static gint
elektroid_delete_file (struct browser *browser, gchar *dir, struct item *item,
		       gboolean has_progress_window)
{
  gint err = 0;
  gchar *path;
  enum path_type type = backend_get_path_type (browser->backend);

  path = path_chain (type, dir, item->name);

  debug_print (1, "Deleting %s...", path);

  if (type == PATH_SYSTEM && g_file_test (path, G_FILE_TEST_IS_SYMLINK))
    {
      //Links must be removed without following them. Otherwise, the contents of the linked directory would be deleted.
      err = browser->fs_ops->delete (browser->backend, path);
      if (err)
	{
	  error_print ("Error while deleting “%s”: %s.", path,
		       g_strerror (-err));
	}
    }
  else if (item->type == ITEM_TYPE_FILE)
    {
      gchar *filename = item_get_filename (item, browser->fs_ops->options);
      gchar *id_path = path_chain (type, dir, filename);
      g_free (filename);
      err = browser->fs_ops->delete (browser->backend, id_path);
      if (err)
	{
	  error_print ("Error while deleting “%s”: %s.", path,
		       g_strerror (-err));
	}
      g_free (id_path);
    }
  else if (item->type == ITEM_TYPE_DIR)
    {
      struct item_iterator iter;
      if (browser->fs_ops->readdir (browser->backend, &iter, path, NULL))
	{
	  err = -ENOTDIR;
	  goto end;
	}

      while (!item_iterator_next (&iter))
	{
	  elektroid_delete_file (browser, path, &iter.item,
				 has_progress_window);

	  if (has_progress_window && !progress_window_is_active ())
	    {
	      item_iterator_free (&iter);
	      err = -ECANCELED;
	      goto end;
	    }
	}

      browser->fs_ops->delete (browser->backend, path);
      item_iterator_free (&iter);
    }

end:
  g_free (path);
  return err;
}

//The runner is run in another thread so everything needed from the GUI is collected in advance.

struct elektroid_delete_items_data
{
  struct browser *browser;
  gchar *dir;
  GPtrArray *items;
  gboolean has_progress_window;
};

static void
elektroid_delete_items_runner (gpointer user_data)
{
  struct elektroid_delete_items_data *data = user_data;

  for (guint i = 0; i < data->items->len; i++)
    {
      if (data->has_progress_window && !progress_window_is_active ())
	{
	  break;
	}

      if (elektroid_delete_file (data->browser, data->dir,
				 g_ptr_array_index (data->items, i),
				 data->has_progress_window))
	{
	  error_print ("Error while deleting file");
	}
    }
}

static void
elektroid_delete_items_consumer (gpointer user_data)
{
  struct elektroid_delete_items_data *data = user_data;

  if (data->browser->fs_ops)
    {
      browser_load_dir_if_needed (data->browser);
    }

  g_ptr_array_free (data->items, TRUE);
  g_free (data->dir);
  g_free (data);
}

void
elektroid_delete_items (struct browser *browser)
{
  GtkTreeIter iter;
  GtkTreeModel *model = gtk_tree_view_get_model (browser->view);
  GtkTreeSelection *selection = gtk_tree_view_get_selection (browser->view);
  GList *rows = gtk_tree_selection_get_selected_rows (selection, NULL);
  struct elektroid_delete_items_data *data =
    g_malloc (sizeof (struct elektroid_delete_items_data));

  data->browser = browser;
  data->dir = g_strdup (browser->dir);
  data->items = g_ptr_array_new_with_free_func (g_free);
  data->has_progress_window = !browser_no_progress_needed (browser);

  for (GList * row = rows; row; row = g_list_next (row))
    {
      if (gtk_tree_model_get_iter (model, &iter, row->data))
	{
	  struct item *item = g_malloc0 (sizeof (struct item));
	  browser_set_item (model, &iter, item);
	  g_ptr_array_add (data->items, item);
	}
    }
  g_list_free_full (rows, (GDestroyNotify) gtk_tree_path_free);

  if (data->has_progress_window)
    {
      progress_window_open (elektroid_delete_items_runner,
			    elektroid_delete_items_consumer, NULL, data,
			    PROGRESS_TYPE_PULSE, _("Deleting Files"),
			    _("Deleting..."), TRUE);
    }
  else
    {
      elektroid_delete_items_runner (data);
      elektroid_delete_items_consumer (data);
    }
}

//The dialog belongs to the current task.
static GtkWidget *overwrite_dialog;

static gboolean
elektroid_run_next (gpointer data)
{
  //These are kept while there are tasks being run.
  static gboolean single_op = FALSE;
  static gboolean audio_link = FALSE;
  static gboolean mono_mix = FALSE;
  GtkTreeIter iter;
  enum task_type type;
  gchar *src;
  gchar *dst;
  gint fs;
  guint batch_id, mode;
  GtkTreePath *path;
  const struct fs_operations *ops = NULL;
  const gchar *status_human = tasks_get_human_status (TASK_STATUS_RUNNING);

  if (tasks_is_running ())
    {
      //This will be called again when the current task ends.
      return FALSE;
    }

  if (overwrite_dialog)
    {
      //The task was canceled while waiting for the user.
      gtk_widget_destroy (overwrite_dialog);
      overwrite_dialog = NULL;
    }

  if (tasks_get_next_queued (&iter, &type, &src, &dst, &fs, &batch_id, &mode))
    {
      ops = backend_get_fs_operations_by_id (BACKEND, fs);
      if (!ops)
	{
	  error_print ("Filesystem not available. Canceling tasks...");
	  g_free (src);
	  g_free (dst);
	  tasks_cancel_all (NULL, NULL);
	}
    }

  if (ops)
    {
      if (ops->options & FS_OPTION_SINGLE_OP)
	{
	  gtk_widget_set_sensitive (remote_box, FALSE);
	  gtk_widget_set_sensitive (fs_combo, FALSE);
	  single_op = TRUE;
	}

      if (ops->options & FS_OPTION_AUDIO_LINK && !audio_link)
	{
	  audio_link = TRUE;
	  g_mutex_lock (&audio.control.controllable.mutex);
	  mono_mix = audio.mono_mix;
	  audio.mono_mix = FALSE;
	  g_mutex_unlock (&audio.control.controllable.mutex);
	  browser_clear_selection (&local_browser);
	  browser_set_selection_active (&local_browser, FALSE);
	  editor_reset (NULL);
	  editor_set_active (FALSE);
	  audio.loop = FALSE;
	}

      gtk_widget_set_sensitive (maction_context.box, FALSE);

      gtk_list_store_set (tasks.list_store, &iter,
			  TASK_LIST_STORE_STATUS_FIELD, TASK_STATUS_RUNNING,
			  TASK_LIST_STORE_STATUS_HUMAN_FIELD, status_human,
			  -1);
      path = gtk_tree_model_get_path (GTK_TREE_MODEL (tasks.list_store),
				      &iter);
      gtk_tree_view_set_cursor (GTK_TREE_VIEW (tasks.tree_view), path, NULL,
				FALSE);
      gtk_tree_path_free (path);
      tasks.transfer.status = TASK_STATUS_RUNNING;
      tasks.transfer.control.controllable.active = TRUE;
      tasks.transfer.control.callback = elektroid_update_progress;
      tasks.transfer.control.parts = 0;
      tasks.transfer.control.part = 0;
      tasks.transfer.control.progress = 0.0;
      tasks.transfer.src = src;
      tasks.transfer.dst = dst;
      tasks.transfer.fs_ops = ops;
      tasks.transfer.batch_id = batch_id;
      tasks.transfer.mode = mode;
      debug_print (1, "Running task type %d from %s to %s (filesystem %s)...",
		   type, tasks.transfer.src, tasks.transfer.dst,
		   tasks.transfer.fs_ops->name);

      tasks_update_current_progress (NULL);

      if (type == TASK_TYPE_UPLOAD)
	{
	  tasks.thread = g_thread_new ("upload_task",
				       elektroid_upload_task_runner, NULL);
	  remote_browser.dirty = TRUE;
	}
      else if (type == TASK_TYPE_DOWNLOAD)
	{
	  tasks.thread = g_thread_new ("download_task",
				       elektroid_download_task_runner, NULL);
	}

      gtk_widget_set_sensitive (tasks.cancel_task_button, TRUE);
    }
  else
    {
      if (single_op)
	{
	  single_op = FALSE;
	  gtk_widget_set_sensitive (remote_box,
				    remote_browser.fs_ops != NULL);
	  gtk_widget_set_sensitive (fs_combo, TRUE);

	  if (remote_browser.dirty)
	    {
	      remote_browser.dirty = FALSE;
	      g_idle_add (browser_load_dir_if_needed, &remote_browser);
	    }
	}

      if (audio_link)
	{
	  audio_link = FALSE;
	  g_mutex_lock (&audio.control.controllable.mutex);
	  audio.mono_mix = mono_mix;
	  g_mutex_unlock (&audio.control.controllable.mutex);
	  editor_set_active (TRUE);
	  browser_set_selection_active (&local_browser, TRUE);
	  audio.loop = editor_is_loop_active ();
	}

      gtk_widget_set_sensitive (maction_context.box, TRUE);
    }

  tasks_check_buttons ();

  return FALSE;
}

static void
elektroid_show_task_overwrite_dialog_response (GtkDialog *dialog,
					       gint response_id,
					       gpointer user_data)
{
  GtkWidget *checkbutton = user_data;
  gboolean apply_to_all =
    gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (checkbutton));

  g_mutex_lock (&tasks.transfer.control.controllable.mutex);
  switch (response_id)
    {
    case GTK_RESPONSE_CANCEL:
    case GTK_RESPONSE_DELETE_EVENT:
      //Cancel current task.
      tasks.transfer.status = TASK_STATUS_CANCELED;
      //Cancel all tasks belonging to the same batch.
      tasks_visit_pending (tasks_visitor_set_batch_canceled);
      break;
    case GTK_RESPONSE_REJECT:
      //Cancel current task.
      tasks.transfer.status = TASK_STATUS_CANCELED;
      if (apply_to_all)
	{
	  //Mark pending tasks as SKIP.
	  tasks_visit_pending (tasks_batch_visitor_set_skip);
	}
      break;
    case GTK_RESPONSE_ACCEPT:
      tasks.transfer.mode = TASK_MODE_REPLACE;
      if (apply_to_all)
	{
	  //Mark pending tasks as REPLACE.
	  tasks_visit_pending (tasks_batch_visitor_set_replace);
	}
      break;
    }

  g_cond_signal (&tasks.transfer.control.cond);
  g_mutex_unlock (&tasks.transfer.control.controllable.mutex);

  overwrite_dialog = NULL;
  gtk_widget_destroy (GTK_WIDGET (dialog));
}

static gboolean
elektroid_show_task_overwrite_dialog (gpointer data)
{
  GtkWidget *dialog;
  GtkWidget *container, *checkbutton;

  dialog = gtk_message_dialog_new (main_window, GTK_DIALOG_MODAL |
				   GTK_DIALOG_USE_HEADER_BAR,
				   GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE,
				   _("Replace file “%s”?"),
				   (gchar *) data);
  g_free (data);
  overwrite_dialog = dialog;
  gtk_dialog_add_buttons (GTK_DIALOG (dialog), _("_Cancel"),
			  GTK_RESPONSE_CANCEL, _("_Skip"),
			  GTK_RESPONSE_REJECT, _("_Replace"),
			  GTK_RESPONSE_ACCEPT, NULL);
  gtk_dialog_set_default_response (GTK_DIALOG (dialog), GTK_RESPONSE_ACCEPT);
  container = gtk_dialog_get_content_area (GTK_DIALOG (dialog));
  checkbutton =
    gtk_check_button_new_with_label (_("Apply this action to all files"));
  gtk_widget_set_hexpand (checkbutton, TRUE);
  gtk_widget_set_halign (checkbutton, GTK_ALIGN_CENTER);
  gtk_widget_show (checkbutton);
  gtk_container_add (GTK_CONTAINER (container), checkbutton);

  gtk_widget_set_visible (dialog, TRUE);
  g_signal_connect (dialog, "response",
		    G_CALLBACK
		    (elektroid_show_task_overwrite_dialog_response),
		    checkbutton);

  return FALSE;
}

//This is called with the task mutex locked.

static void
elektroid_check_file_and_wait (gchar *path, struct backend *backend,
			       const struct fs_operations *fs_ops)
{
  if (fs_ops->file_exists && fs_ops->file_exists (backend, path))
    {
      switch (tasks.transfer.mode)
	{
	case TASK_MODE_ASK:
	  g_idle_add (elektroid_show_task_overwrite_dialog, g_strdup (path));
	  while (tasks.transfer.mode == TASK_MODE_ASK &&
		 tasks.transfer.status == TASK_STATUS_RUNNING &&
		 tasks.transfer.control.controllable.active)
	    {
	      g_cond_wait (&tasks.transfer.control.cond,
			   &tasks.transfer.control.controllable.mutex);
	    }
	  break;
	case TASK_MODE_SKIP:
	  tasks.transfer.status = TASK_STATUS_CANCELED;
	  break;
	}
    }

  //Nothing must be overwritten if the task was canceled while waiting.
  if (!tasks.transfer.control.controllable.active)
    {
      tasks.transfer.status = TASK_STATUS_CANCELED;
    }
}

static void
elektroid_set_transfer_status_from_err (gint err)
{
  gboolean active =
    controllable_is_active (&tasks.transfer.control.controllable);

  if (!active || err == -ECANCELED)
    {
      tasks.transfer.status = TASK_STATUS_CANCELED;
    }
  else
    {
      tasks.transfer.status = err ? TASK_STATUS_COMPLETED_ERROR :
	TASK_STATUS_COMPLETED_OK;
    }
}

static gboolean
elektroid_reload_after_upload (gpointer data)
{
  gchar *dst_dir = data;

  if (remote_browser.fs_ops && remote_browser.dir &&
      tasks.transfer.fs_ops == remote_browser.fs_ops &&
      !strncmp (dst_dir, remote_browser.dir, strlen (remote_browser.dir)))
    {
      browser_load_dir_if_needed (&remote_browser);
    }

  g_free (dst_dir);

  return FALSE;
}

//The remote browser must not be used from the task threads as it belongs to
//the GUI and might change or be reset while the task is running.

static gpointer
elektroid_upload_task_runner (gpointer data)
{
  gint err;
  struct idata idata;
  gchar *upload_path;
  const struct fs_operations *fs_ops = tasks.transfer.fs_ops;

  debug_print (1, "Local path: %s", tasks.transfer.src);
  debug_print (1, "Remote path: %s", tasks.transfer.dst);

  if (fs_ops->mkdir && fs_ops->mkdir (BACKEND, tasks.transfer.dst))
    {
      error_print ("Error while creating remote %s dir", tasks.transfer.dst);
      tasks.transfer.status = TASK_STATUS_COMPLETED_ERROR;
      goto end;
    }

  err = fs_ops->load (BACKEND, tasks.transfer.src, &idata,
		      &tasks.transfer.control);
  if (err)
    {
      error_print ("Error while loading file");
      elektroid_set_transfer_status_from_err (err);
      goto end;
    }

  debug_print (1, "Writing from file %s (filesystem %s)...",
	       tasks.transfer.src, fs_ops->name);

  upload_path = fs_ops->get_upload_path (BACKEND, fs_ops, tasks.transfer.dst,
					 tasks.transfer.src, &idata);
  if (!upload_path)
    {
      error_print ("Error while getting the upload path");
      tasks.transfer.status = TASK_STATUS_COMPLETED_ERROR;
      goto cleanup;
    }

  g_mutex_lock (&tasks.transfer.control.controllable.mutex);
  elektroid_check_file_and_wait (upload_path, BACKEND, fs_ops);
  g_mutex_unlock (&tasks.transfer.control.controllable.mutex);

  if (tasks.transfer.status != TASK_STATUS_CANCELED)
    {
      err = fs_ops->upload (BACKEND, upload_path, &idata,
			    &tasks.transfer.control);
      if (err)
	{
	  error_print ("Error while uploading");
	}
      else if (!(fs_ops->options & FS_OPTION_SINGLE_OP))
	{
	  g_idle_add (elektroid_reload_after_upload,
		      g_path_get_dirname (upload_path));
	}
      elektroid_set_transfer_status_from_err (err);
    }

  g_free (upload_path);

cleanup:
  idata_clear (&idata);
end:
  g_idle_add (tasks_complete_current, &tasks);
  g_idle_add (elektroid_run_next, NULL);
  return NULL;
}

struct elektroid_task_paths
{
  gchar *src;
  gchar *dst;
};

//Adding tasks might take long as directories are read recursively. Thus, it is
//done in 3 steps. First, everything needed from the GUI is collected. Then, the
//runner, which might be run in another thread and must not use GTK, builds the
//list of paths. Finally, the consumer adds the tasks from the main loop.

struct elektroid_add_tasks_data
{
  enum task_type type;
  GPtrArray *names;		//Paths relative to src_dirs
  GPtrArray *src_dirs;
  gchar *dst_dir;
  struct browser *move_browser;	//If set, paths are moved inside this browser and no tasks are created.
  const struct fs_operations *move_fs_ops;
  const struct fs_operations *local_fs_ops;
  const struct fs_operations *remote_fs_ops;
  GArray *paths;
  gboolean has_progress_window;
  gboolean canceled;
};

static struct elektroid_add_tasks_data *
elektroid_add_tasks_data_new (enum task_type type, const gchar *dst_dir,
			      gboolean has_progress_window)
{
  struct elektroid_add_tasks_data *data =
    g_malloc0 (sizeof (struct elektroid_add_tasks_data));
  data->type = type;
  data->names = g_ptr_array_new_with_free_func (g_free);
  data->src_dirs = g_ptr_array_new_with_free_func (g_free);
  data->dst_dir = g_strdup (dst_dir);
  data->local_fs_ops = local_browser.fs_ops;
  data->remote_fs_ops = remote_browser.fs_ops;
  data->paths = g_array_new (FALSE, FALSE,
			     sizeof (struct elektroid_task_paths));
  data->has_progress_window = has_progress_window;
  return data;
}

static void
elektroid_add_tasks_data_add_path (struct elektroid_add_tasks_data *data,
				   gchar *src, gchar *dst)
{
  struct elektroid_task_paths paths = {.src = src,.dst = dst };
  g_array_append_val (data->paths, paths);
}

static gboolean
elektroid_add_tasks_is_canceled (struct elektroid_add_tasks_data *data)
{
  if (data->has_progress_window && !progress_window_is_active ())
    {
      data->canceled = TRUE;
    }
  return data->canceled;
}

static void
elektroid_add_upload_task_path (struct elektroid_add_tasks_data *data,
				const gchar *rel_path, const gchar *src_dir)
{
  struct item_iterator iter;
  gchar *path, *src_abs_path, *rel_path_trans;
  enum path_type type = backend_get_path_type (BACKEND);

  if (elektroid_add_tasks_is_canceled (data))
    {
      return;
    }

  rel_path_trans = path_translate (PATH_SYSTEM, rel_path);
  src_abs_path = path_chain (PATH_SYSTEM, src_dir, rel_path_trans);
  g_free (rel_path_trans);

  //Check if the item is a dir. If error, it's not.
  if (data->local_fs_ops->readdir (NULL, &iter, src_abs_path, NULL))
    {
      rel_path_trans = path_translate (type, rel_path);
      gchar *dst_abs_path = path_chain (type, data->dst_dir, rel_path_trans);
      g_free (rel_path_trans);

      elektroid_add_tasks_data_add_path (data, src_abs_path,
					 g_path_get_dirname (dst_abs_path));
      g_free (dst_abs_path);
      return;
    }

  //If there is no mkdir, there is no recursive case.
  while (data->remote_fs_ops->mkdir && !data->canceled &&
	 !item_iterator_next (&iter))
    {
      path = path_chain (PATH_INTERNAL, rel_path, iter.item.name);
      elektroid_add_upload_task_path (data, path, src_dir);
      g_free (path);
    }

  item_iterator_free (&iter);
  g_free (src_abs_path);
}

static gpointer
elektroid_download_task_runner (gpointer userdata)
{
  gint err;
  struct idata idata;
  gchar *dst_path;
  const struct fs_operations *fs_ops = tasks.transfer.fs_ops;

  debug_print (1, "Remote path: %s", tasks.transfer.src);
  debug_print (1, "Local dir: %s", tasks.transfer.dst);

  if (system_mkdir (NULL, tasks.transfer.dst))
    {
      error_print ("Error while creating local %s dir", tasks.transfer.dst);
      tasks.transfer.status = TASK_STATUS_COMPLETED_ERROR;
      goto end;
    }

  err = fs_ops->download (BACKEND, tasks.transfer.src, &idata,
			  &tasks.transfer.control);
  if (err)
    {
      error_print ("Error while downloading");
      elektroid_set_transfer_status_from_err (err);
      goto end;
    }

  dst_path = fs_ops->get_download_path (BACKEND, fs_ops, tasks.transfer.dst,
					tasks.transfer.src, &idata);
  if (!dst_path)
    {
      error_print ("Error while getting the download path");
      tasks.transfer.status = TASK_STATUS_COMPLETED_ERROR;
      goto cleanup;
    }

  g_mutex_lock (&tasks.transfer.control.controllable.mutex);
  elektroid_check_file_and_wait (dst_path, NULL, local_browser.fs_ops);
  g_mutex_unlock (&tasks.transfer.control.controllable.mutex);

  if (tasks.transfer.status != TASK_STATUS_CANCELED)
    {
      debug_print (1, "Writing %d bytes to file %s (filesystem %s)...",
		   idata.content->len, dst_path, fs_ops->name);
      err = fs_ops->save (BACKEND, dst_path, &idata, &tasks.transfer.control);
      if (err)
	{
	  error_print ("Error while saving %s", dst_path);
	  tasks.transfer.status = TASK_STATUS_COMPLETED_ERROR;
	}
      else
	{
	  tasks.transfer.status = TASK_STATUS_COMPLETED_OK;
	  g_idle_add (browser_load_dir_if_needed, &local_browser);
	}
    }

  g_free (dst_path);

cleanup:
  idata_clear (&idata);
end:
  g_idle_add (tasks_complete_current, &tasks);
  g_idle_add (elektroid_run_next, NULL);
  return NULL;
}

static void
elektroid_add_download_task_path (struct elektroid_add_tasks_data *data,
				  const gchar *rel_path, const gchar *src_dir)
{
  struct item_iterator iter;
  gchar *path, *filename, *src_abs_path, *rel_path_trans;
  enum path_type type = backend_get_path_type (BACKEND);

  if (elektroid_add_tasks_is_canceled (data))
    {
      return;
    }

  rel_path_trans = path_translate (type, rel_path);
  src_abs_path = path_chain (type, src_dir, rel_path_trans);
  g_free (rel_path_trans);

  //Check if the item is a dir. If error, it's not.
  if (data->remote_fs_ops->readdir (BACKEND, &iter, src_abs_path, NULL))
    {
      rel_path_trans = path_translate (PATH_SYSTEM, rel_path);
      gchar *dst_abs_path = path_chain (PATH_SYSTEM, data->dst_dir,
					rel_path_trans);
      g_free (rel_path_trans);

      elektroid_add_tasks_data_add_path (data, src_abs_path,
					 g_path_get_dirname (dst_abs_path));
      g_free (dst_abs_path);
      return;
    }

  while (!data->canceled && !item_iterator_next (&iter))
    {
      filename = item_get_filename (&iter.item, data->remote_fs_ops->options);
      path = path_chain (PATH_INTERNAL, rel_path, filename);
      elektroid_add_download_task_path (data, path, src_dir);
      g_free (path);
      g_free (filename);
    }

  item_iterator_free (&iter);
  g_free (src_abs_path);
}

static void
elektroid_move_path (struct elektroid_add_tasks_data *data,
		     const gchar *name, const gchar *src_dir)
{
  gint err;
  gchar *src_path, *dst_path;
  struct backend *backend = data->move_browser->backend;
  enum path_type type = backend_get_path_type (backend);

  if (!strcmp (src_dir, data->dst_dir))
    {
      debug_print (1, MSG_WARN_SAME_SRC_DST);
      return;
    }

  if (!data->move_fs_ops->move)
    {
      error_print ("Moving is not supported by this filesystem");
      return;
    }

  src_path = path_chain (type, src_dir, name);
  dst_path = path_chain (type, data->dst_dir, name);
  err = data->move_fs_ops->move (backend, src_path, dst_path);
  if (err)
    {
      error_print ("Error while moving from “%s” to “%s”: %s.",
		   src_path, dst_path, g_strerror (-err));
    }
  g_free (src_path);
  g_free (dst_path);
}

static void
elektroid_add_tasks_runner (gpointer user_data)
{
  struct elektroid_add_tasks_data *data = user_data;

  for (guint i = 0; i < data->names->len; i++)
    {
      const gchar *name = g_ptr_array_index (data->names, i);
      const gchar *src_dir = g_ptr_array_index (data->src_dirs, i);

      if (elektroid_add_tasks_is_canceled (data))
	{
	  break;
	}

      if (data->move_browser)
	{
	  elektroid_move_path (data, name, src_dir);
	}
      else if (data->type == TASK_TYPE_UPLOAD)
	{
	  elektroid_add_upload_task_path (data, name, src_dir);
	}
      else
	{
	  elektroid_add_download_task_path (data, name, src_dir);
	}
    }
}

static void
elektroid_add_tasks_consumer (gpointer user_data)
{
  struct elektroid_add_tasks_data *data = user_data;
  //The device might have been lost while preparing the tasks.
  gboolean add = !data->canceled && data->remote_fs_ops &&
    backend_check (BACKEND) &&
    backend_get_fs_operations_by_id (BACKEND, data->remote_fs_ops->id) ==
    data->remote_fs_ops;

  for (guint i = 0; i < data->paths->len; i++)
    {
      struct elektroid_task_paths *paths =
	&g_array_index (data->paths, struct elektroid_task_paths, i);
      if (add)
	{
	  tasks_add (data->type, paths->src, paths->dst,
		     data->remote_fs_ops->id, BACKEND);
	}
      g_free (paths->src);
      g_free (paths->dst);
    }

  if (add && data->paths->len)
    {
      tasks.batch_id++;
      g_idle_add (elektroid_run_next, NULL);
    }

  if (data->move_browser && data->move_browser->fs_ops)
    {
      browser_load_dir_if_needed (data->move_browser);
    }

  g_array_free (data->paths, TRUE);
  g_ptr_array_free (data->names, TRUE);
  g_ptr_array_free (data->src_dirs, TRUE);
  g_free (data->dst_dir);
  g_free (data);
}

static void
elektroid_add_tasks_start (struct elektroid_add_tasks_data *data)
{
  //The window is modal but it is still possible to drop files from other applications.
  if (data->has_progress_window && progress_window_is_open ())
    {
      error_print ("Another operation is in progress. Skipping...");
      data->canceled = TRUE;
      elektroid_add_tasks_consumer (data);
      return;
    }

  if (data->has_progress_window)
    {
      gboolean move = data->move_browser != NULL;
      progress_window_open (elektroid_add_tasks_runner,
			    elektroid_add_tasks_consumer, NULL, data,
			    PROGRESS_TYPE_PULSE,
			    move ? _("Moving Files") : _("Preparing Tasks"),
			    move ? _("Moving...") : _("Waiting..."), TRUE);
    }
  else
    {
      elektroid_add_tasks_runner (data);
      elektroid_add_tasks_consumer (data);
    }
}

static void
elektroid_add_tasks_from_selection (enum task_type type, struct browser *src,
				    struct browser *dst)
{
  GtkTreeIter iter;
  struct item item;
  struct elektroid_add_tasks_data *data;
  GtkTreeModel *model = gtk_tree_view_get_model (src->view);
  GtkTreeSelection *sel = gtk_tree_view_get_selection (src->view);
  GList *rows = gtk_tree_selection_get_selected_rows (sel, NULL);

  if (!rows || !remote_browser.fs_ops)
    {
      g_list_free_full (rows, (GDestroyNotify) gtk_tree_path_free);
      return;
    }

  data = elektroid_add_tasks_data_new (type, dst->dir,
				       !browser_no_progress_needed (src));

  for (GList * row = rows; row; row = g_list_next (row))
    {
      if (gtk_tree_model_get_iter (model, &iter, row->data))
	{
	  browser_set_item (model, &iter, &item);
	  g_ptr_array_add (data->names, type == TASK_TYPE_UPLOAD ?
			   g_strdup (item.name) :
			   item_get_filename (&item, src->fs_ops->options));
	  g_ptr_array_add (data->src_dirs, g_strdup (src->dir));
	}
    }
  g_list_free_full (rows, (GDestroyNotify) gtk_tree_path_free);

  elektroid_add_tasks_start (data);
}

void
elektroid_add_upload_tasks (GtkWidget *object, gpointer data)
{
  elektroid_add_tasks_from_selection (TASK_TYPE_UPLOAD, &local_browser,
				      &remote_browser);
}

void
elektroid_add_download_tasks (GtkWidget *object, gpointer data)
{
  elektroid_add_tasks_from_selection (TASK_TYPE_DOWNLOAD, &remote_browser,
				      &local_browser);
}

static void
elektroid_update_progress (struct task_control *control)
{
  g_idle_add (tasks_update_current_progress, NULL);
}

static void
elektroid_set_fs (GtkWidget *object, gpointer data)
{
  GtkTreeIter iter;
  GValue fsv = G_VALUE_INIT;
  gint fs;
  const struct fs_operations *fs_ops;

  if (gtk_combo_box_get_active_iter (GTK_COMBO_BOX (fs_combo), &iter))
    {
      gtk_tree_model_get_value (GTK_TREE_MODEL (fs_list_store),
				&iter, FS_LIST_STORE_ID_FIELD, &fsv);
      fs = g_value_get_uint (&fsv);
      g_value_unset (&fsv);

      fs_ops = backend_get_fs_operations_by_id (BACKEND, fs);
    }
  else
    {
      fs_ops = NULL;
    }

  browser_set_reload_item_in_editor (&local_browser, FALSE);
  browser_remote_set_fs_operations (fs_ops);
  browser_set_reload_item_in_editor (&local_browser, TRUE);
}

static gboolean
elektroid_fill_fs_combo_bg (gpointer data)
{
  const struct fs_operations *fs_ops;
  GSList *e;
  gboolean any = FALSE;

  g_signal_handlers_block_by_func (fs_combo, G_CALLBACK (elektroid_set_fs),
				   NULL);

  gtk_list_store_clear (fs_list_store);

  e = BACKEND->fs_ops;
  while (e)
    {
      fs_ops = e->data;
      if (fs_ops->gui_name)
	{
	  any = TRUE;
	  gtk_list_store_insert_with_values (fs_list_store, NULL, -1,
					     FS_LIST_STORE_ID_FIELD,
					     fs_ops->id,
					     FS_LIST_STORE_ICON_FIELD,
					     fs_ops->gui_icon,
					     FS_LIST_STORE_NAME_FIELD,
					     _(fs_ops->gui_name), -1);
	}
      e = e->next;
    }

  g_signal_handlers_unblock_by_func (fs_combo, G_CALLBACK (elektroid_set_fs),
				     NULL);

  browser_set_reload_item_in_editor (&local_browser, FALSE);
  if (any)
    {
      debug_print (1, "Selecting first filesystem...");
      gtk_combo_box_set_active (GTK_COMBO_BOX (fs_combo), 0);
    }
  else
    {
      debug_print (1, "No filesystems. Unsetting the remote browser...");
      browser_reset (&remote_browser);
      elektroid_check_backend ();
    }
  browser_set_reload_item_in_editor (&local_browser, TRUE);

  return FALSE;
}

static void
elektroid_set_device_consumer (gpointer data)
{
  struct elektroid_set_device_data *set_device_data = data;

  elektroid_update_midi_status ();

  if (set_device_data->err)
    {
      if (set_device_data->err != -ECANCELED)
	{
	  error_print ("Error while connecting: %s",
		       g_strerror (-set_device_data->err));
	  elektroid_show_error_msg (_("Device “%s” not recognized: %s"),
				    set_device_data->backend_device.name,
				    g_strerror (-set_device_data->err));

	  gtk_combo_box_set_active (GTK_COMBO_BOX (devices_combo), -1);
	  elektroid_check_backend_int (FALSE);
	}

      gtk_combo_box_set_active (GTK_COMBO_BOX (devices_combo), -1);
      elektroid_check_backend_int (FALSE);
    }
  else
    {
      elektroid_fill_fs_combo_bg (NULL);
      maction_menu_setup (&maction_context);
    }

  controllable_clear (&set_device_data->controllable);
  g_free (set_device_data);
}

static void
elektroid_set_device_runner (gpointer user_data)
{
  struct elektroid_set_device_data *data = user_data;
  struct backend_device *backend_device = &data->backend_device;
  struct controllable *controllable = &data->controllable;

  data->err = backend_init_connector (BACKEND, backend_device, NULL,
				      controllable);
}

static void
elektroid_set_device_cancel (gpointer data)
{
  struct elektroid_set_device_data *set_device_data = data;
  controllable_set_active (&set_device_data->controllable, FALSE);
}

static void
elektroid_set_device (GtkWidget *object, gpointer data)
{
  GtkTreeIter iter;
  gchar *id, *name, *connector_name;
  struct elektroid_set_device_data *set_device_data;

  elektroid_cancel_all_tasks_and_wait ();

  if (backend_check (BACKEND))
    {
      browser_reset (&remote_browser);	//This stops the thread using the backend.
    }

  if (!gtk_combo_box_get_active_iter (GTK_COMBO_BOX (devices_combo), &iter))
    {
      return;
    }

  if (backend_check (BACKEND))
    {
      backend_destroy (BACKEND);
    }

  set_device_data = g_malloc (sizeof (struct elektroid_set_device_data));

  gtk_tree_model_get (GTK_TREE_MODEL (devices_list_store), &iter,
		      DEVICES_LIST_STORE_TYPE_FIELD,
		      &set_device_data->backend_device.type,
		      DEVICES_LIST_STORE_ID_FIELD, &id,
		      DEVICES_LIST_STORE_NAME_FIELD, &name,
		      DEVICES_LIST_STORE_CONNECTOR_NAME_FIELD,
		      &connector_name, -1);

  strcpy (set_device_data->backend_device.id, id);
  strcpy (set_device_data->backend_device.name, name);

  maction_menu_clear (&maction_context);

  if (set_device_data->backend_device.type == BE_TYPE_SYSTEM ||
      set_device_data->backend_device.type == BE_TYPE_NO_MIDI ||
      connector_name)
    {
      backend_init_connector (BACKEND, &set_device_data->backend_device,
			      connector_name, NULL);
      elektroid_update_midi_status ();
      elektroid_fill_fs_combo_bg (NULL);
      maction_menu_setup (&maction_context);
      g_free (set_device_data);
    }
  else
    {
      controllable_init (&set_device_data->controllable);
      progress_window_open (elektroid_set_device_runner,
			    elektroid_set_device_consumer,
			    elektroid_set_device_cancel, set_device_data,
			    PROGRESS_TYPE_PULSE, _("Connecting to Device"),
			    _("Connecting..."), TRUE);
    }

  g_free (id);
  g_free (name);
  g_free (connector_name);
}

static void
elektroid_add_upload_task_slot (struct elektroid_add_tasks_data *data,
				const gchar *src_file_path, gint slot)
{
  GtkTreeIter iter;
  struct item item;
  gchar *filename;
  GtkTreeModel *model = gtk_tree_view_get_model (remote_browser.view);

  if (gtk_tree_model_get_iter (model, &iter, remote_browser.dnd_motion_path))
    {
      for (gint i = 0; i < slot; i++)
	{
	  if (!gtk_tree_model_iter_next (model, &iter))
	    {
	      return;
	    }
	}

      browser_set_item (model, &iter, &item);

      filename = item_get_filename (&item, remote_browser.fs_ops->options);
      elektroid_add_tasks_data_add_path (data, g_strdup (src_file_path),
					 path_chain (PATH_INTERNAL,
						     remote_browser.dir,
						     filename));
      g_free (filename);
    }
}

void
elektroid_browser_drag_data_received (struct browser *browser,
				      const gchar *type_name, gchar **uris,
				      gboolean has_progress_window)
{
  struct elektroid_add_tasks_data *data;
  gboolean from_remote = !strcmp (type_name, TEXT_URI_LIST_ELEKTROID);
  gboolean to_remote = browser == &remote_browser;
  enum path_type type = PATH_TYPE_FROM_DND_TYPE (type_name);

  data = elektroid_add_tasks_data_new (to_remote ? TASK_TYPE_UPLOAD :
				       TASK_TYPE_DOWNLOAD, browser->dir,
				       has_progress_window);
  if (from_remote == to_remote)
    {
      data->move_browser = browser;
      data->move_fs_ops = browser->fs_ops;
      if (BROWSER_IS_SYSTEM (browser))
	{
	  //Moving inside a system browser takes no time.
	  data->has_progress_window = FALSE;
	}
    }

  for (gint i = 0; uris[i] != NULL; i++)
    {
      gchar *src_path = path_filename_from_uri (type, uris[i]);
      if (!src_path)
	{
	  error_print ("Invalid URI “%s”. Skipping...", uris[i]);
	  continue;
	}

      if (to_remote && !from_remote &&
	  remote_browser.fs_ops->options & FS_OPTION_SLOT_STORAGE)
	{
	  elektroid_add_upload_task_slot (data, src_path, i);
	}
      else
	{
	  g_ptr_array_add (data->names, g_path_get_basename (src_path));
	  g_ptr_array_add (data->src_dirs, g_path_get_dirname (src_path));
	}

      g_free (src_path);
    }

  elektroid_add_tasks_start (data);
}

static void
elektroid_exit ()
{
  tasks_cancel_all (NULL, NULL);	//No other task must be run.
  tasks_stop_thread ();

  progress_window_destroy ();
  microbrute_destroy ();
  autosampler_destroy ();
  preferences_window_destroy ();
  name_window_destroy ();

  browser_destroy_all ();
  editor_destroy ();

  if (backend_check (BACKEND))
    {
      backend_destroy (BACKEND);
    }

  gtk_widget_destroy (GTK_WIDGET (main_window));
}

#if defined(__APPLE__)
static void
elektroid_quit_action (GSimpleAction *action, GVariant *parameter,
		       gpointer user_data)
{
  elektroid_exit ();
}

static void
elektroid_preferences_action (GSimpleAction *action, GVariant *parameter,
			      gpointer user_data)
{
  preferences_window_open ();
}

static void
elektroid_about_action (GSimpleAction *action, GVariant *parameter,
			gpointer user_data)
{
  gtk_dialog_run (GTK_DIALOG (about_dialog));
  gtk_widget_hide (GTK_WIDGET (about_dialog));
}
#endif

static gboolean
elektroid_delete_main_window (GtkWidget *widget, GdkEvent *event,
			      gpointer data)
{
  elektroid_exit ();
  return FALSE;
}

static gchar **
elektroid_get_file_as_lines (const gchar *file)
{
  gchar *content;

  if (g_file_get_contents (file, &content, NULL, NULL))
    {
      gchar **lines;
      gchar *last_new_line = strrchr (content, '\n');

      if (last_new_line != NULL)
	{
	  *last_new_line = 0;
	}
      lines = g_strsplit (content, "\n", 0);
      g_free (content);

      return lines;
    }
  else
    {
      return NULL;
    }
}

static void
elektroid_about_set_authors (const gchar *section_name, const gchar *file)
{
  gchar **lines = elektroid_get_file_as_lines (file);
  if (lines)
    {
      gtk_about_dialog_set_authors (about_dialog, (const gchar **) lines);
      g_strfreev (lines);
    }
}

static void
elektroid_about_add_credit_section (const gchar *section_name,
				    const gchar *file)
{
  gchar **lines = elektroid_get_file_as_lines (file);
  if (lines)
    {
      gtk_about_dialog_add_credit_section (about_dialog,
					   section_name,
					   (const gchar **) lines);
      g_strfreev (lines);
    }
}

static void
elektroid_startup (GApplication *gapp, gpointer *user_data)
{
  GtkCssProvider *css_provider;
  GtkWidget *refresh_devices_button;
  GtkBuilder *builder;

  if (local_dir)
    {
      //Check the directory passed by `-l`
      gchar *abs_local_dir = g_canonicalize_filename (local_dir, NULL);
      g_free (local_dir);
      preferences_set_string (PREF_KEY_LOCAL_DIR,
			      get_system_startup_path (abs_local_dir));
      g_free (abs_local_dir);
    }

  builder = gtk_builder_new ();
  gchar *ui_path = g_build_filename (get_data_dir (), "elektroid.ui", NULL);
  gtk_builder_add_from_file (builder, ui_path, NULL);
  g_free (ui_path);

  css_provider = gtk_css_provider_new ();
  gchar *css_path = g_build_filename (get_data_dir (), "elektroid.css", NULL);
  gtk_css_provider_load_from_path (css_provider, css_path, NULL);
  g_free (css_path);
  gtk_style_context_add_provider_for_screen (gdk_screen_get_default (),
					     GTK_STYLE_PROVIDER
					     (css_provider),
					     GTK_STYLE_PROVIDER_PRIORITY_USER);

  main_window = GTK_WINDOW (gtk_builder_get_object (builder, "main_window"));

  about_dialog =
    GTK_ABOUT_DIALOG (gtk_builder_get_object (builder, "about_dialog"));
  gtk_about_dialog_set_version (about_dialog, PACKAGE_VERSION);

  gchar *authors_path = g_build_filename (get_data_dir (),
					  "AUTHORS", NULL);
  elektroid_about_set_authors (_("Authors"), authors_path);
  g_free (authors_path);

  gchar *libraries_path = g_build_filename (get_data_dir (),
					    "libraries.html", NULL);
  elektroid_about_add_credit_section (_("Libraries"), libraries_path);
  g_free (libraries_path);

  gchar *thanks_path = g_build_filename (get_data_dir (), "THANKS", NULL);
  elektroid_about_add_credit_section (_("Acknowledgements"), thanks_path);
  g_free (thanks_path);

  maction_context.box =
    GTK_WIDGET (gtk_builder_get_object (builder, "menu_actions_box"));

  main_popover =
    GTK_POPOVER (gtk_builder_get_object (builder, "main_popover"));
  gtk_popover_set_constrain_to (main_popover, GTK_POPOVER_CONSTRAINT_NONE);
  show_remote_button =
    GTK_WIDGET (gtk_builder_get_object (builder, "show_remote_button"));
  g_object_set (G_OBJECT (show_remote_button), "role",
		GTK_BUTTON_ROLE_CHECK, NULL);
  preferences_button =
    GTK_WIDGET (gtk_builder_get_object (builder, "preferences_button"));
  about_button =
    GTK_WIDGET (gtk_builder_get_object (builder, "about_button"));

  local_name_entry =
    GTK_WIDGET (gtk_builder_get_object (builder, "local_name_entry"));
  local_box = GTK_WIDGET (gtk_builder_get_object (builder, "local_box"));
  remote_box = GTK_WIDGET (gtk_builder_get_object (builder, "remote_box"));
  local_side = GTK_WIDGET (gtk_builder_get_object (builder, "local_side"));
  remote_side = GTK_WIDGET (gtk_builder_get_object (builder, "remote_side"));
  tasks_box = GTK_WIDGET (gtk_builder_get_object (builder, "tasks_box"));
  backend_status_label =
    GTK_LABEL (gtk_builder_get_object (builder, "backend_status_label"));
  host_audio_status_label =
    GTK_LABEL (gtk_builder_get_object (builder, "host_audio_status_label"));
  host_midi_status_label =
    GTK_LABEL (gtk_builder_get_object (builder, "host_midi_status_label"));

  g_signal_connect (GTK_WIDGET (main_window), "delete-event",
		    G_CALLBACK (elektroid_delete_main_window), NULL);

  g_signal_connect (show_remote_button, "clicked",
		    G_CALLBACK (elektroid_show_remote_clicked), NULL);

  g_signal_connect (preferences_button, "clicked",
		    G_CALLBACK (elektroid_open_preferences), NULL);

  g_signal_connect (about_button, "clicked",
		    G_CALLBACK (elektroid_show_about), NULL);

  devices_list_store =
    GTK_LIST_STORE (gtk_builder_get_object (builder, "devices_list_store"));
  devices_combo =
    GTK_WIDGET (gtk_builder_get_object (builder, "devices_combo"));
  refresh_devices_button =
    GTK_WIDGET (gtk_builder_get_object (builder, "refresh_devices_button"));
  g_signal_connect (devices_combo, "changed",
		    G_CALLBACK (elektroid_set_device), NULL);
  g_signal_connect (refresh_devices_button, "clicked",
		    G_CALLBACK (elektroid_refresh_devices_clicked), NULL);

  editor_box = GTK_WIDGET (gtk_builder_get_object (builder, "editor_box"));

  gtk_label_set_text (backend_status_label, _("Not connected"));

  fs_list_store =
    GTK_LIST_STORE (gtk_builder_get_object (builder, "fs_list_store"));
  fs_combo = GTK_WIDGET (gtk_builder_get_object (builder, "fs_combo"));
  g_signal_connect (fs_combo, "changed", G_CALLBACK (elektroid_set_fs), NULL);

  browser_init_all (builder);
  name_window_init (builder);
  preferences_window_init (builder);
  editor_init (builder);
  elektroid_update_midi_status ();
  tasks_init (builder);
  progress_window_init (builder);

  microbrute_init ();
  autosampler_init (builder);

  g_object_set (G_OBJECT (show_remote_button), "active",
		preferences_get_boolean (PREF_KEY_SHOW_REMOTE), NULL);

  gtk_widget_set_sensitive (remote_box, FALSE);

  elektroid_show_remote (preferences_get_boolean (PREF_KEY_SHOW_REMOTE));	//This triggers both browsers initializations.

  GtkEntryBuffer *buf = gtk_entry_get_buffer (GTK_ENTRY (local_name_entry));
  gtk_entry_buffer_set_text (buf, g_get_host_name (), -1);

#if defined(__APPLE__)
  GSimpleAction *quit_action = g_simple_action_new ("quit", NULL);
  g_signal_connect (quit_action, "activate",
		    G_CALLBACK (elektroid_quit_action), NULL);
  g_action_map_add_action (G_ACTION_MAP (gapp), G_ACTION (quit_action));

  GSimpleAction *preferences_action =
    g_simple_action_new ("preferences", NULL);
  g_signal_connect (preferences_action, "activate",
		    G_CALLBACK (elektroid_preferences_action), NULL);
  g_action_map_add_action (G_ACTION_MAP (gapp),
			   G_ACTION (preferences_action));

  const gchar *quit_accels[] = { "<Meta>q", NULL };
  gtk_application_set_accels_for_action (GTK_APPLICATION (gapp),
					 "app.quit", quit_accels);

  const gchar *prefs_accels[] = { "<Meta>comma", NULL };
  gtk_application_set_accels_for_action (GTK_APPLICATION (gapp),
					 "app.preferences", prefs_accels);

  GSimpleAction *about_action = g_simple_action_new ("about", NULL);
  g_signal_connect (about_action, "activate",
		    G_CALLBACK (elektroid_about_action), NULL);
  g_action_map_add_action (G_ACTION_MAP (gapp), G_ACTION (about_action));
#endif

  g_object_unref (builder);
}

#if defined(__linux__)
static gboolean
elektroid_signal_handler (gpointer data)
{
  elektroid_exit ();
  return FALSE;
}
#endif

static void
elektroid_activate (GApplication *gapp, gpointer *user_data)
{
  gtk_application_add_window (GTK_APPLICATION (gapp),
			      GTK_WINDOW (main_window));
  gtk_window_present (GTK_WINDOW (main_window));
}

static gboolean
elektroid_increment_debug_level (const gchar *option_name,
				 const gchar *value,
				 gpointer data, GError **error)
{
  debug_level++;
  return TRUE;
}

const GOptionEntry CMD_PARAMS[] = {
  {
   .long_name = "verbosity",
   .short_name = 'v',
   .flags = G_OPTION_FLAG_NO_ARG,
   .arg = G_OPTION_ARG_CALLBACK,
   .arg_data = elektroid_increment_debug_level,
   .description =
   "Increase verbosity. For more verbosity use it more than once.",
   .arg_description = NULL,
   },
  {
   .long_name = "local-directory",
   .short_name = 'l',
   .flags = G_OPTION_FLAG_NONE,
   .arg = G_OPTION_ARG_FILENAME,
   .arg_data = &local_dir,
   .description = "Local directory at startup",
   .arg_description = "DIRECTORY",
   },
  {NULL}
};

int
main (int argc, char *argv[])
{
  gint err;
  GtkApplication *app;

#if defined(__linux__)
  g_unix_signal_add (SIGHUP, elektroid_signal_handler, NULL);
  g_unix_signal_add (SIGINT, elektroid_signal_handler, NULL);
  g_unix_signal_add (SIGTERM, elektroid_signal_handler, NULL);
#endif

  setlocale (LC_ALL, "");
  bindtextdomain (PACKAGE, LOCALEDIR);
  textdomain (PACKAGE);

  regconn_register ();
  regma_register ();
  regpref_register ();

  preferences_load ();

  g_set_prgname ("io.github.dagargo.Elektroid");

  app = gtk_application_new ("io.github.dagargo.Elektroid",
			     G_APPLICATION_NON_UNIQUE);

  g_signal_connect (app, "startup", G_CALLBACK (elektroid_startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (elektroid_activate), NULL);

  g_application_add_main_option_entries (G_APPLICATION (app), CMD_PARAMS);

  err = g_application_run (G_APPLICATION (app), argc, argv);

  g_object_unref (app);

  preferences_save ();
  preferences_free ();

  regconn_unregister ();
  regma_unregister ();
  regpref_unregister ();

  return err;
}

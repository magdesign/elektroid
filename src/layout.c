/*
 *   layout.c
 *   Copyright (C) 2026 Elektroid contributors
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

#include "browser.h"
#include "editor.h"
#include "layout.h"

//Below this width there is only space for a single panel.
#define NARROW_WIDTH 720
//The same applies to this height, as in a phone in landscape.
#define NARROW_HEIGHT 420
//Below this height the editor and the tasks share the same space.
#define SHORT_HEIGHT 600
//Below this width the controls use less space.
#define COMPACT_WIDTH 960

#define DEFAULT_WIDTH 1000
#define DEFAULT_HEIGHT 680

#define LIST_HEIGHT 200
#define LIST_HEIGHT_COMPACT 90

//Space needed by the window decorations around a dialog.
#define DIALOG_MARGIN_WIDTH 24
#define DIALOG_MARGIN_HEIGHT 60

enum layout_mode
{
  LAYOUT_FULL,			//Everything is visible.
  LAYOUT_SHORT,			//Both browsers are visible and there is a switch for the editor and the tasks.
  LAYOUT_NARROW			//Only a panel is visible.
};

struct layout_dialog
{
  const gchar *name;
  GtkWidget *window;
  GtkWidget *content;		//NULL until the dialog needs to be adapted.
  gint width;
};

static struct layout_dialog dialogs[] = {
  {.name = "autosampler_window"},
  {.name = "name_window"},
  {.name = "preferences_window"},
  {.name = "progress_window"},
  {.name = "record_window"},
  {.name = "tags_window"}
};

static GtkWidget *main_window;
static GtkWidget *panels[LAYOUT_PAGES];
static GtkWidget *nav_buttons[LAYOUT_PAGES];
static GtkWidget *nav_box;
static GtkWidget *browsers_paned;
static GtkWidget *editor_paned;
static GtkWidget *tasks_paned;
static GtkWidget *narrow_box;
static GtkWidget *local_name_entry;
static GtkWidget *local_scrolled_window;
static GtkWidget *remote_scrolled_window;
static GtkWidget *editor_tools_box;
static GtkWidget *editor_mix_box;
static GtkWidget *editor_tools_separator;
static GtkWidget *sample_info_box;
static GtkWidget *sample_info_separator_1;
static GtkWidget *sample_info_separator_2;
static GtkWidget *host_status_box;
static GtkWidget *autosampler_box;
static GtkTreeViewColumn *task_type_column;
static GtkTreeViewColumn *task_destination_column;

static enum layout_mode mode;
static gboolean compact;
static gboolean few_columns;
static gboolean in_narrow_box;
static gint width;
static gint height;
static guint update_source;
static gboolean remote_enabled;
static gboolean editor_enabled = TRUE;
static enum layout_page page;	//The panel in the narrow mode.
static enum layout_page bottom_page = LAYOUT_PAGE_EDITOR;	//The panel under the browsers in the short mode.

static gboolean
layout_page_is_enabled (enum layout_page p)
{
  switch (p)
    {
    case LAYOUT_PAGE_REMOTE:
    case LAYOUT_PAGE_TASKS:
      return remote_enabled;
    case LAYOUT_PAGE_EDITOR:
      return editor_enabled;
    default:
      return TRUE;
    }
}

static gboolean
layout_page_is_visible (enum layout_page p)
{
  if (!layout_page_is_enabled (p))
    {
      return FALSE;
    }

  if (mode == LAYOUT_NARROW)
    {
      return p == page;
    }

  if (mode == LAYOUT_SHORT && (p == LAYOUT_PAGE_EDITOR ||
			       p == LAYOUT_PAGE_TASKS))
    {
      return p == bottom_page;
    }

  return TRUE;
}

//Even if any of its children is hidden, GtkPaned uses the touch events around the
//last position of the handle. Because of this, the panels need to be moved.

static void
layout_move_panels (gboolean narrow)
{
  if (narrow == in_narrow_box)
    {
      return;
    }

  in_narrow_box = narrow;

  for (gint i = 0; i < LAYOUT_PAGES; i++)
    {
      GtkWidget *parent = gtk_widget_get_parent (panels[i]);
      g_object_ref (panels[i]);
      gtk_container_remove (GTK_CONTAINER (parent), panels[i]);
      if (narrow)
	{
	  gtk_box_pack_start (GTK_BOX (narrow_box), panels[i], TRUE, TRUE, 0);
	}
    }

  if (!narrow)
    {
      gtk_paned_pack1 (GTK_PANED (browsers_paned), panels[LAYOUT_PAGE_LOCAL],
		       TRUE, FALSE);
      gtk_paned_pack2 (GTK_PANED (browsers_paned), panels[LAYOUT_PAGE_REMOTE],
		       TRUE, FALSE);
      gtk_paned_pack2 (GTK_PANED (editor_paned), panels[LAYOUT_PAGE_EDITOR],
		       TRUE, FALSE);
      gtk_paned_pack2 (GTK_PANED (tasks_paned), panels[LAYOUT_PAGE_TASKS],
		       FALSE, FALSE);
    }

  for (gint i = 0; i < LAYOUT_PAGES; i++)
    {
      g_object_unref (panels[i]);
    }

  gtk_widget_set_visible (narrow_box, narrow);
  gtk_widget_set_visible (tasks_paned, !narrow);
}

static void
layout_update ()
{
  gboolean narrow = mode == LAYOUT_NARROW;
  gboolean bottom_switch = editor_enabled && remote_enabled;
  GtkOrientation orientation;
  GtkStyleContext *context;

  if (!layout_page_is_enabled (page))
    {
      page = LAYOUT_PAGE_LOCAL;
    }
  if (!layout_page_is_enabled (bottom_page))
    {
      bottom_page = editor_enabled ? LAYOUT_PAGE_EDITOR : LAYOUT_PAGE_TASKS;
    }

  for (gint i = 0; i < LAYOUT_PAGES; i++)
    {
      gboolean bottom = i == LAYOUT_PAGE_EDITOR || i == LAYOUT_PAGE_TASKS;
      gtk_widget_set_visible (panels[i], layout_page_is_visible (i));
      gtk_widget_set_visible (nav_buttons[i], layout_page_is_enabled (i) &&
			      (narrow || bottom));
    }

  layout_move_panels (narrow);

  gtk_widget_set_visible (nav_box, narrow || (mode == LAYOUT_SHORT &&
					      bottom_switch));

  //These do not emit any signal if the button is already active.
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON
				(nav_buttons[narrow ? page : bottom_page]),
				TRUE);

  gtk_widget_set_visible (local_name_entry, remote_enabled && !narrow);
  gtk_widget_set_margin_end (panels[LAYOUT_PAGE_LOCAL],
			     remote_enabled && !narrow ? 6 : 0);
  gtk_widget_set_margin_start (panels[LAYOUT_PAGE_REMOTE], narrow ? 0 : 6);

  gtk_widget_set_size_request (local_scrolled_window, -1,
			       mode == LAYOUT_FULL ? LIST_HEIGHT :
			       LIST_HEIGHT_COMPACT);
  gtk_widget_set_size_request (remote_scrolled_window, -1,
			       mode == LAYOUT_FULL ? LIST_HEIGHT :
			       LIST_HEIGHT_COMPACT);

  orientation = narrow ? GTK_ORIENTATION_VERTICAL :
    GTK_ORIENTATION_HORIZONTAL;
  gtk_orientable_set_orientation (GTK_ORIENTABLE (editor_tools_box),
				  orientation);
  gtk_orientable_set_orientation (GTK_ORIENTABLE (sample_info_box),
				  orientation);
  gtk_box_set_spacing (GTK_BOX (editor_mix_box), narrow ? 3 : 6);
  gtk_widget_set_visible (editor_tools_separator, !narrow);
  gtk_widget_set_visible (sample_info_separator_1, !narrow);
  gtk_widget_set_visible (sample_info_separator_2, !narrow);

  gtk_widget_set_visible (host_status_box, !narrow);
  gtk_tree_view_column_set_visible (task_type_column, !narrow);
  gtk_tree_view_column_set_visible (task_destination_column, !narrow);

  context = gtk_widget_get_style_context (main_window);
  if (compact)
    {
      gtk_style_context_add_class (context, "compact");
    }
  else
    {
      gtk_style_context_remove_class (context, "compact");
    }

  //The buttons of the narrow mode are used with a finger and keep their size.
  if (narrow)
    {
      gtk_style_context_add_class (context, "narrow");
    }
  else
    {
      gtk_style_context_remove_class (context, "narrow");
    }

  //If there is not much space, it is better used by the browsers.
  if (!narrow)
    {
      gtk_container_child_set (GTK_CONTAINER (editor_paned),
			       panels[LAYOUT_PAGE_EDITOR], "resize",
			       mode == LAYOUT_FULL, NULL);
    }

  browser_set_layout (narrow, few_columns);
}

static gboolean
layout_update_mode (gpointer data)
{
  enum layout_mode new_mode;
  gboolean new_compact, new_few_columns;

  update_source = 0;

  if (width < NARROW_WIDTH || height < NARROW_HEIGHT)
    {
      new_mode = LAYOUT_NARROW;
    }
  else if (height < SHORT_HEIGHT)
    {
      new_mode = LAYOUT_SHORT;
    }
  else
    {
      new_mode = LAYOUT_FULL;
    }
  new_compact = new_mode != LAYOUT_FULL || width < COMPACT_WIDTH;
  new_few_columns = width < COMPACT_WIDTH;

  if (new_mode != mode || new_compact != compact ||
      new_few_columns != few_columns)
    {
      mode = new_mode;
      compact = new_compact;
      few_columns = new_few_columns;
      layout_update ();
    }

  return G_SOURCE_REMOVE;
}

static void
layout_size_allocate (GtkWidget *widget, GtkAllocation *allocation,
		      gpointer data)
{
  width = allocation->width;
  height = allocation->height;
  //The visibility of the widgets can not be changed while allocating.
  if (!update_source)
    {
      update_source = g_idle_add_full (G_PRIORITY_HIGH_IDLE,
				       layout_update_mode, NULL, NULL);
    }
}

static void
layout_nav_toggled (GtkToggleButton *button, gpointer data)
{
  enum layout_page p = GPOINTER_TO_INT (data);
  if (gtk_toggle_button_get_active (button))
    {
      layout_show_page (p);
    }
}

void
layout_show_page (enum layout_page p)
{
  if (!layout_page_is_enabled (p))
    {
      return;
    }

  if (mode == LAYOUT_NARROW)
    {
      page = p;
    }
  if (p == LAYOUT_PAGE_EDITOR || p == LAYOUT_PAGE_TASKS)
    {
      bottom_page = p;
    }
  layout_update ();
}

void
layout_set_remote_enabled (gboolean enabled)
{
  remote_enabled = enabled;
  layout_update ();
}

void
layout_set_editor_enabled (gboolean enabled)
{
  editor_enabled = enabled;
  layout_update ();
}

//With this, the window can be smaller than its contents. Otherwise, it would not be
//possible to reduce its size to the point in which the mode changes.

static GtkWidget *
layout_wrap_content (GtkWindow *window)
{
  GtkWidget *content = gtk_bin_get_child (GTK_BIN (window));
  GtkWidget *scrolled = gtk_scrolled_window_new (NULL, NULL);
  GtkWidget *viewport = gtk_viewport_new (NULL, NULL);

  g_object_ref (content);
  gtk_container_remove (GTK_CONTAINER (window), content);
  gtk_viewport_set_shadow_type (GTK_VIEWPORT (viewport), GTK_SHADOW_NONE);
  gtk_container_add (GTK_CONTAINER (viewport), content);
  gtk_container_add (GTK_CONTAINER (scrolled), viewport);
  gtk_container_add (GTK_CONTAINER (window), scrolled);
  g_object_unref (content);
  gtk_widget_show (viewport);
  gtk_widget_show (scrolled);

  return scrolled;
}

static void
layout_get_monitor_size (gint *w, gint *h)
{
  GdkRectangle r;
  GdkDisplay *display = gdk_display_get_default ();
  gint monitors = gdk_display_get_n_monitors (display);

  *w = G_MAXINT;
  *h = G_MAXINT;
  for (gint i = 0; i < monitors; i++)
    {
      gdk_monitor_get_workarea (gdk_display_get_monitor (display, i), &r);
      if (r.width <= 0 || r.height <= 0)
	{
	  //The size might not be known yet.
	  continue;
	}
      *w = MIN (*w, r.width);
      *h = MIN (*h, r.height);
    }
}

//The dialogs have a fixed size. If any does not fit in the screen, its size is
//reduced and its contents can be scrolled.

static void
layout_fit_dialogs ()
{
  gint w, h;

  layout_get_monitor_size (&w, &h);
  w -= DIALOG_MARGIN_WIDTH;
  h -= DIALOG_MARGIN_HEIGHT;

  gtk_orientable_set_orientation (GTK_ORIENTABLE (autosampler_box),
				  w <
				  NARROW_WIDTH ? GTK_ORIENTATION_VERTICAL :
				  GTK_ORIENTATION_HORIZONTAL);

  for (gint i = 0; i < G_N_ELEMENTS (dialogs); i++)
    {
      struct layout_dialog *d = &dialogs[i];

      if (!d->content)
	{
	  GtkRequisition min;
	  GtkWidget *scrolled;

	  gtk_widget_get_preferred_size (d->window, &min, NULL);
	  if (min.width <= w && min.height <= h)
	    {
	      continue;
	    }

	  gtk_widget_get_size_request (d->window, &d->width, NULL);
	  gtk_widget_set_size_request (d->window, -1, -1);
	  d->content = gtk_bin_get_child (GTK_BIN (d->window));
	  scrolled = layout_wrap_content (GTK_WINDOW (d->window));
	  gtk_scrolled_window_set_propagate_natural_width
	    (GTK_SCROLLED_WINDOW (scrolled), TRUE);
	  gtk_scrolled_window_set_propagate_natural_height
	    (GTK_SCROLLED_WINDOW (scrolled), TRUE);
	  gtk_window_set_resizable (GTK_WINDOW (d->window), TRUE);
	}

      gtk_widget_set_size_request (d->content, MIN (d->width, w), -1);
    }
}

static void
layout_monitors_changed (GdkScreen *screen, gpointer data)
{
  layout_fit_dialogs ();
}

void
layout_init (GtkBuilder *builder)
{
  gint w, h;
  GtkWidget *scrolled;
  GdkScreen *screen = gdk_screen_get_default ();
  static const gchar *PANELS[] = {
    "local_side", "remote_side", "editor_box", "tasks_box"
  };
  static const gchar *NAV_BUTTONS[] = {
    "nav_local_button", "nav_remote_button", "nav_editor_button",
    "nav_tasks_button"
  };

  main_window = GTK_WIDGET (gtk_builder_get_object (builder, "main_window"));
  nav_box = GTK_WIDGET (gtk_builder_get_object (builder, "nav_box"));
  narrow_box = GTK_WIDGET (gtk_builder_get_object (builder, "narrow_box"));
  tasks_paned = GTK_WIDGET (gtk_builder_get_object (builder, "tasks_paned"));
  browsers_paned =
    GTK_WIDGET (gtk_builder_get_object (builder, "browsers_paned"));
  editor_paned =
    GTK_WIDGET (gtk_builder_get_object (builder, "editor_paned"));
  local_name_entry =
    GTK_WIDGET (gtk_builder_get_object (builder, "local_name_entry"));
  local_scrolled_window =
    GTK_WIDGET (gtk_builder_get_object (builder, "local_scrolled_window"));
  remote_scrolled_window =
    GTK_WIDGET (gtk_builder_get_object (builder, "remote_scrolled_window"));
  editor_tools_box =
    GTK_WIDGET (gtk_builder_get_object (builder, "editor_tools_box"));
  editor_mix_box =
    GTK_WIDGET (gtk_builder_get_object (builder, "editor_mix_box"));
  editor_tools_separator =
    GTK_WIDGET (gtk_builder_get_object (builder, "editor_tools_separator"));
  sample_info_box =
    GTK_WIDGET (gtk_builder_get_object (builder, "sample_info_box"));
  sample_info_separator_1 =
    GTK_WIDGET (gtk_builder_get_object (builder, "sample_info_separator_1"));
  sample_info_separator_2 =
    GTK_WIDGET (gtk_builder_get_object (builder, "sample_info_separator_2"));
  host_status_box =
    GTK_WIDGET (gtk_builder_get_object (builder, "host_status_box"));
  autosampler_box =
    GTK_WIDGET (gtk_builder_get_object (builder, "autosampler_box"));
  task_type_column =
    GTK_TREE_VIEW_COLUMN (gtk_builder_get_object (builder,
						  "task_type_column"));
  task_destination_column =
    GTK_TREE_VIEW_COLUMN (gtk_builder_get_object (builder,
						  "task_destination_column"));

  for (gint i = 0; i < LAYOUT_PAGES; i++)
    {
      panels[i] = GTK_WIDGET (gtk_builder_get_object (builder, PANELS[i]));
      nav_buttons[i] =
	GTK_WIDGET (gtk_builder_get_object (builder, NAV_BUTTONS[i]));
      g_signal_connect (nav_buttons[i], "toggled",
			G_CALLBACK (layout_nav_toggled), GINT_TO_POINTER (i));
    }

  for (gint i = 0; i < G_N_ELEMENTS (dialogs); i++)
    {
      dialogs[i].window =
	GTK_WIDGET (gtk_builder_get_object (builder, dialogs[i].name));
    }

  scrolled = layout_wrap_content (GTK_WINDOW (main_window));
  //This would delay or block the touch events in the lists.
  gtk_scrolled_window_set_kinetic_scrolling (GTK_SCROLLED_WINDOW (scrolled),
					     FALSE);
  g_signal_connect (scrolled, "size-allocate",
		    G_CALLBACK (layout_size_allocate), NULL);

  layout_get_monitor_size (&w, &h);
  gtk_window_set_default_size (GTK_WINDOW (main_window),
			       MIN (DEFAULT_WIDTH, w),
			       MIN (DEFAULT_HEIGHT, h));

  layout_fit_dialogs ();
  g_signal_connect (screen, "size-changed",
		    G_CALLBACK (layout_monitors_changed), NULL);
  g_signal_connect (screen, "monitors-changed",
		    G_CALLBACK (layout_monitors_changed), NULL);
}

void
layout_destroy ()
{
  if (update_source)
    {
      g_source_remove (update_source);
      update_source = 0;
    }
}

/*
 *   layout.h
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

#ifndef LAYOUT_H
#define LAYOUT_H

#include <gtk/gtk.h>

enum layout_page
{
  LAYOUT_PAGE_LOCAL,
  LAYOUT_PAGE_REMOTE,
  LAYOUT_PAGE_EDITOR,
  LAYOUT_PAGE_TASKS,
  LAYOUT_PAGES
};

void layout_init (GtkBuilder * builder);

void layout_destroy ();

//This only has effect if there is no space for all the panels.
void layout_show_page (enum layout_page page);

void layout_set_remote_enabled (gboolean enabled);

void layout_set_editor_enabled (gboolean enabled);

#endif

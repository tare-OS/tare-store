/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <gnome-software.h>

G_BEGIN_DECLS

GHashTable	*gs_packagekit_apt_hosts_load		(const gchar	*lists_dir,
							 GCancellable	*cancellable);
const gchar	*gs_packagekit_apt_hosts_lookup		(GHashTable	*hosts,
							 const gchar	*origin);
gboolean	 gs_packagekit_apt_hosts_refine_app	(GHashTable	*hosts,
							 GsApp		*app);

G_END_DECLS

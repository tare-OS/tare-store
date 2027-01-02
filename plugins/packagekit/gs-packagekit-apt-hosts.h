/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <gnome-software.h>

G_BEGIN_DECLS

/* What apt checks the signatures of its sources with */
#define GS_PACKAGEKIT_APT_SQV "/usr/bin/sqv"

/* What says who maintains a package */
#define GS_PACKAGEKIT_APT_CACHE "/usr/bin/apt-cache"

GHashTable	*gs_packagekit_apt_hosts_load		(const gchar	*lists_dir,
							 GCancellable	*cancellable);
const gchar	*gs_packagekit_apt_hosts_lookup		(GHashTable	*hosts,
							 const gchar	*origin);
gboolean	 gs_packagekit_apt_hosts_refine_app	(GHashTable	*hosts,
							 GsApp		*app);

GHashTable	*gs_packagekit_apt_hosts_load_verified	(const gchar	*lists_dir,
							 const gchar * const *keyrings,
							 GCancellable	*cancellable);
gboolean	 gs_packagekit_apt_hosts_is_verified	(GHashTable	*verified,
							 const gchar	*origin);
void		 gs_packagekit_apt_hosts_app_add_packages	(GsApp		*app,
							 GPtrArray	*packages);
GHashTable	*gs_packagekit_apt_hosts_load_maintainers	(GPtrArray	*packages,
							 GCancellable	*cancellable);
gboolean	 gs_packagekit_apt_hosts_app_is_verified	(GHashTable	*verified,
							 GHashTable	*maintainers,
							 GsApp		*app);
gboolean	 gs_packagekit_apt_hosts_app_is_unsourced	(GHashTable	*maintainers,
							 GsApp		*app);

G_END_DECLS

/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * Copyright (C) 2024 Red Hat <www.redhat.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

/* The certificate DKMS signs the modules it builds with, where Debian's DKMS
 * makes it. With Secure Boot on, the kernel loads such a module only once the
 * firmware was told to trust this key. */
#define GS_DKMS_KEY_FILENAME "/var/lib/dkms/mok.pub"

/* An app whose metainfo has this custom value set to "True" is a driver DKMS
 * builds: it does not start with Secure Boot on until the key is enrolled. */
#define GS_DKMS_METADATA_KEY "GnomeSoftware::requires-dkms-key"

/* The password of an enrolment is made for that one request: the person
 * types it once, at the firmware's screen of the next start, on a keyboard
 * with the US layout whatever theirs is. Digits from 1 to 9 are where every
 * layout has them. */
#define GS_DKMS_PASSWORD_LEN 4

/*
 * GsDkmsKeyState:
 * @GS_DKMS_KEY_STATE_NOT_NEEDED: there is nothing to enrol: Secure Boot is
 *    off or could not be read, or DKMS has made no key
 * @GS_DKMS_KEY_STATE_NOT_ENROLLED: the firmware does not trust the key
 * @GS_DKMS_KEY_STATE_PENDING: the firmware was asked to trust the key and
 *    asks the person at the next start
 * @GS_DKMS_KEY_STATE_ENROLLED: the firmware trusts the key
 *
 * What is left to do for the modules DKMS signs to load.
 */
typedef enum {
	GS_DKMS_KEY_STATE_NOT_NEEDED,
	GS_DKMS_KEY_STATE_NOT_ENROLLED,
	GS_DKMS_KEY_STATE_PENDING,
	GS_DKMS_KEY_STATE_ENROLLED,
} GsDkmsKeyState;

/* Whether @password is one gs_dkms_dup_new_password() makes. The helper that
 * runs as root takes nothing else. */
static inline gboolean
gs_dkms_password_is_valid (const gchar *password)
{
	if (password == NULL)
		return FALSE;
	for (gsize i = 0; i < GS_DKMS_PASSWORD_LEN; i++) {
		if (password[i] < '1' || password[i] > '9')
			return FALSE;
	}
	return password[GS_DKMS_PASSWORD_LEN] == '\0';
}

gchar		*gs_dkms_dup_new_password		(void);

gboolean	 gs_dkms_secureboot_enabled_from_output	(const gchar		*standard_output);
GsDkmsKeyState	 gs_dkms_key_state_from_output		(const gchar		*standard_output);

void		 gs_dkms_get_key_state_async		(GCancellable		*cancellable,
							 GAsyncReadyCallback	 callback,
							 gpointer		 user_data);
GsDkmsKeyState	 gs_dkms_get_key_state_finish		(GAsyncResult		*result,
							 GError			**error);
void		 gs_dkms_enroll_async			(const gchar		*password,
							 GCancellable		*cancellable,
							 GAsyncReadyCallback	 callback,
							 gpointer		 user_data);
gboolean	 gs_dkms_enroll_finish			(GAsyncResult		*result,
							 GError			**error);

G_END_DECLS

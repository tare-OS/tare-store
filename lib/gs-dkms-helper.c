/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * Copyright (C) 2024 Red Hat <www.redhat.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/*
 * Asks the firmware to trust the key of the modules DKMS builds. The store
 * runs this as root through pkexec, which is the one thing about that key a
 * user may not do, and it does nothing else: it takes no argument, the key
 * is the one file DKMS keeps, and all it reads is the password of the
 * request, which is digits. What the person then confirms at the firmware's
 * screen is that key and no other.
 */

#include "config.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <gio/gio.h>

#include "gs-dkms-private.h"

/* by its path: root's PATH is not to decide what runs */
#define MOKUTIL "/usr/bin/mokutil"

/* The password and the end of its line, or %NULL for anything else. */
static gchar *
read_password (void)
{
	gchar line[GS_DKMS_PASSWORD_LEN + 2];
	gsize length;

	if (fgets (line, sizeof line, stdin) == NULL)
		return NULL;

	length = strlen (line);
	if (length > 0 && line[length - 1] == '\n')
		line[length - 1] = '\0';

	/* and nothing after it */
	if (fgetc (stdin) != EOF)
		return NULL;

	return gs_dkms_password_is_valid (line) ? g_strdup (line) : NULL;
}

/* Only root may have written the key a request is made for. */
static gboolean
key_is_roots (void)
{
	struct stat key;

	return lstat (GS_DKMS_KEY_FILENAME, &key) == 0 &&
	       S_ISREG (key.st_mode) &&
	       key.st_uid == 0 &&
	       (key.st_mode & (S_IWGRP | S_IWOTH)) == 0;
}

static gboolean
run_mokutil (const gchar * const  *argv,
	     const gchar          *standard_input,
	     GError              **error)
{
	const gchar *environment[] = { "LC_ALL=C", NULL };
	g_autoptr(GSubprocessLauncher) launcher = NULL;
	g_autoptr(GSubprocess) subprocess = NULL;
	g_autofree gchar *standard_error = NULL;

	launcher = g_subprocess_launcher_new ((standard_input != NULL ? G_SUBPROCESS_FLAGS_STDIN_PIPE : G_SUBPROCESS_FLAGS_NONE) |
					      G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
					      G_SUBPROCESS_FLAGS_STDERR_PIPE);
	g_subprocess_launcher_set_environ (launcher, (gchar **) environment);

	subprocess = g_subprocess_launcher_spawnv (launcher, argv, error);
	if (subprocess == NULL ||
	    !g_subprocess_communicate_utf8 (subprocess, standard_input, NULL, NULL, &standard_error, error))
		return FALSE;

	if (!g_subprocess_get_successful (subprocess)) {
		g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s",
			     standard_error != NULL && *standard_error != '\0' ?
			     g_strstrip (standard_error) : "it failed and did not say why");
		return FALSE;
	}

	return TRUE;
}

int
main (int   argc,
      char *argv[])
{
	const gchar *import_argv[] = { MOKUTIL, "--import", GS_DKMS_KEY_FILENAME, NULL };
	const gchar *timeout_argv[] = { MOKUTIL, "--timeout", "-1", NULL };
	g_autofree gchar *password = NULL;
	g_autofree gchar *standard_input = NULL;
	g_autoptr(GError) local_error = NULL;

	if (argc != 1) {
		g_printerr ("%s takes no arguments, and the password of the request on its input.\n", argv[0]);
		return 2;
	}

	password = read_password ();
	if (password == NULL) {
		g_printerr ("The password of the request is %d digits from 1 to 9.\n", GS_DKMS_PASSWORD_LEN);
		return 2;
	}

	if (!key_is_roots ()) {
		g_printerr ("%s is not a file that only root can write, so it is not enrolled.\n", GS_DKMS_KEY_FILENAME);
		return 1;
	}

	/* mokutil asks for the password twice */
	standard_input = g_strdup_printf ("%s\n%s\n", password, password);
	if (!run_mokutil (import_argv, standard_input, &local_error)) {
		g_printerr ("mokutil did not take the key: %s\n", local_error->message);
		return 1;
	}

	/* The firmware's screen goes away after ten seconds with nobody at
	 * the keyboard, and the request with it. Without a timeout it waits
	 * for the person who asked. The request stands either way. */
	if (!run_mokutil (timeout_argv, NULL, &local_error))
		g_printerr ("mokutil did not turn the timeout off: %s\n", local_error->message);

	return 0;
}

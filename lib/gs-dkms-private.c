/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * Copyright (C) 2024 Red Hat <www.redhat.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/*
 * The key of the modules DKMS builds, and the firmware's trust in it.
 *
 * Reading the state needs no privilege: mokutil answers any user. Only the
 * request to enrol the key writes the firmware's variables, which root alone
 * may do, so that one step runs gnome-software-dkms-helper through pkexec.
 *
 * Each call runs mokutil on a thread of its own: starting a program and
 * waiting for its answer are not for the main thread.
 */

#include "config.h"

#include <string.h>

#include "gs-dkms-private.h"

/* pkexec's own exit codes: the person closed the password window, or may not
 * run the helper */
#define PKEXEC_DISMISSED 126
#define PKEXEC_NOT_AUTHORIZED 127

/**
 * gs_dkms_dup_new_password:
 *
 * Makes the password of one enrolment request: %GS_DKMS_PASSWORD_LEN digits
 * from 1 to 9.
 *
 * Returns: (transfer full): a new password
 */
gchar *
gs_dkms_dup_new_password (void)
{
	gchar *password = g_new0 (gchar, GS_DKMS_PASSWORD_LEN + 1);

	for (gsize i = 0; i < GS_DKMS_PASSWORD_LEN; i++)
		password[i] = (gchar) ('0' + g_random_int_range (1, 10));

	return password;
}

/**
 * gs_dkms_secureboot_enabled_from_output:
 * @standard_output: (nullable): what `mokutil --sb-state` wrote
 *
 * Returns: %TRUE if @standard_output says Secure Boot is on
 */
gboolean
gs_dkms_secureboot_enabled_from_output (const gchar *standard_output)
{
	/* mokutil has no exit code for this (its issue 88), and says more
	 * after this line on some machines */
	return standard_output != NULL &&
	       g_str_has_prefix (standard_output, "SecureBoot enabled");
}

/**
 * gs_dkms_key_state_from_output:
 * @standard_output: (nullable): what `mokutil --test-key` wrote
 *
 * Returns: the state @standard_output gives the key, which is
 *    %GS_DKMS_KEY_STATE_NOT_NEEDED for an answer this does not know, as
 *    the one for a key file that is not there
 */
GsDkmsKeyState
gs_dkms_key_state_from_output (const gchar *standard_output)
{
	if (standard_output == NULL)
		return GS_DKMS_KEY_STATE_NOT_NEEDED;

	/* mokutil has no exit code for these either. A user who is not root
	 * gets a line about the kernel's keyring first. */
	if (strstr (standard_output, " is not enrolled") != NULL)
		return GS_DKMS_KEY_STATE_NOT_ENROLLED;
	if (strstr (standard_output, " is already in the enrollment request") != NULL)
		return GS_DKMS_KEY_STATE_PENDING;
	if (strstr (standard_output, " is already enrolled") != NULL ||
	    strstr (standard_output, " is already in db") != NULL)
		return GS_DKMS_KEY_STATE_ENROLLED;

	return GS_DKMS_KEY_STATE_NOT_NEEDED;
}

/* Runs @argv to its end and gives what it wrote. mokutil's answers are read
 * as text, so it is asked for them in English. */
static gboolean
gs_dkms_run (const gchar * const  *argv,
	     const gchar          *standard_input,
	     gchar               **out_stdout,
	     gchar               **out_stderr,
	     gint                 *out_exit_status,
	     GCancellable         *cancellable,
	     GError              **error)
{
	g_autoptr(GSubprocessLauncher) launcher = NULL;
	g_autoptr(GSubprocess) subprocess = NULL;
	g_autoptr(GError) local_error = NULL;

	launcher = g_subprocess_launcher_new ((standard_input != NULL ? G_SUBPROCESS_FLAGS_STDIN_PIPE : G_SUBPROCESS_FLAGS_NONE) |
					      G_SUBPROCESS_FLAGS_STDOUT_PIPE |
					      G_SUBPROCESS_FLAGS_STDERR_PIPE);
	g_subprocess_launcher_setenv (launcher, "LC_ALL", "C", TRUE);

	subprocess = g_subprocess_launcher_spawnv (launcher, argv, error);
	if (subprocess == NULL)
		return FALSE;

	/* The input is a few bytes, which the pipe takes at once. A program
	 * which ended without reading them, as pkexec does when the person
	 * closes its window, says why in how it ended and what it wrote. */
	if (standard_input != NULL) {
		GOutputStream *input = g_subprocess_get_stdin_pipe (subprocess);

		if (!g_output_stream_write_all (input, standard_input, strlen (standard_input),
						NULL, cancellable, &local_error) &&
		    !g_error_matches (local_error, G_IO_ERROR, G_IO_ERROR_BROKEN_PIPE)) {
			g_propagate_error (error, g_steal_pointer (&local_error));
			return FALSE;
		}
	}

	/* closes the input, which ends the line for the program */

	if (!g_subprocess_communicate_utf8 (subprocess, NULL, cancellable,
					    out_stdout, out_stderr, error))
		return FALSE;

	*out_exit_status = g_subprocess_get_if_exited (subprocess) ?
			   g_subprocess_get_exit_status (subprocess) : -1;
	return TRUE;
}

static void
gs_dkms_get_key_state_thread (GTask        *task,
			      gpointer      source_object,
			      gpointer      task_data,
			      GCancellable *cancellable)
{
	const gchar *secureboot_argv[] = { "mokutil", "--sb-state", NULL };
	const gchar *key_argv[] = { "mokutil", "--test-key", GS_DKMS_KEY_FILENAME, NULL };
	g_autofree gchar *secureboot_stdout = NULL;
	g_autofree gchar *key_stdout = NULL;
	g_autoptr(GError) local_error = NULL;
	gint exit_status;

	/* without mokutil, or without its answer, nothing can be enrolled
	 * from here: the driver's page stays as any other */
	if (!gs_dkms_run (secureboot_argv, NULL, &secureboot_stdout, NULL, &exit_status, cancellable, &local_error) ||
	    !gs_dkms_secureboot_enabled_from_output (secureboot_stdout) ||
	    !gs_dkms_run (key_argv, NULL, &key_stdout, NULL, &exit_status, cancellable, &local_error)) {
		if (g_error_matches (local_error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
			g_task_return_error (task, g_steal_pointer (&local_error));
			return;
		}
		if (local_error != NULL)
			g_debug ("dkms: mokutil could not be asked: %s", local_error->message);
		g_task_return_int (task, GS_DKMS_KEY_STATE_NOT_NEEDED);
		return;
	}

	g_task_return_int (task, gs_dkms_key_state_from_output (key_stdout));
}

/**
 * gs_dkms_get_key_state_async:
 * @cancellable: (nullable): a #GCancellable
 * @callback: called when the state is known
 * @user_data: data for @callback
 *
 * Asks whether the firmware trusts the key of the modules DKMS builds.
 * Finish it with gs_dkms_get_key_state_finish().
 */
void
gs_dkms_get_key_state_async (GCancellable        *cancellable,
			     GAsyncReadyCallback  callback,
			     gpointer             user_data)
{
	g_autoptr(GTask) task = NULL;

	task = g_task_new (NULL, cancellable, callback, user_data);
	g_task_set_source_tag (task, gs_dkms_get_key_state_async);
	g_task_run_in_thread (task, gs_dkms_get_key_state_thread);
}

/**
 * gs_dkms_get_key_state_finish:
 * @result: the result of gs_dkms_get_key_state_async()
 * @error: return location for a #GError, which is only set when the call
 *    was cancelled
 *
 * Returns: the state of the key; %GS_DKMS_KEY_STATE_NOT_NEEDED with @error
 */
GsDkmsKeyState
gs_dkms_get_key_state_finish (GAsyncResult  *result,
			      GError       **error)
{
	gssize state;

	g_return_val_if_fail (g_task_is_valid (result, NULL), GS_DKMS_KEY_STATE_NOT_NEEDED);
	g_return_val_if_fail (g_async_result_is_tagged (result, gs_dkms_get_key_state_async), GS_DKMS_KEY_STATE_NOT_NEEDED);

	state = g_task_propagate_int (G_TASK (result), error);
	return state < 0 ? GS_DKMS_KEY_STATE_NOT_NEEDED : (GsDkmsKeyState) state;
}

static void
gs_dkms_enroll_thread (GTask        *task,
		       gpointer      source_object,
		       gpointer      task_data,
		       GCancellable *cancellable)
{
	const gchar *argv[] = { "pkexec", LIBEXECDIR "/gnome-software-dkms-helper", NULL };
	const gchar *password = task_data;
	g_autofree gchar *standard_input = g_strconcat (password, "\n", NULL);
	g_autofree gchar *standard_error = NULL;
	g_autoptr(GError) local_error = NULL;
	gint exit_status;

	if (!gs_dkms_run (argv, standard_input, NULL, &standard_error, &exit_status, cancellable, &local_error)) {
		g_task_return_error (task, g_steal_pointer (&local_error));
		return;
	}

	if (exit_status == 0) {
		g_task_return_boolean (task, TRUE);
	} else if (exit_status == PKEXEC_DISMISSED) {
		g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
					 "The password window was closed");
	} else {
		/* what the helper, or pkexec, said was wrong */
		g_task_return_new_error (task, G_IO_ERROR,
					 exit_status == PKEXEC_NOT_AUTHORIZED ? G_IO_ERROR_PERMISSION_DENIED : G_IO_ERROR_FAILED,
					 "%s", standard_error != NULL ? g_strstrip (standard_error) : "");
	}
}

/**
 * gs_dkms_enroll_async:
 * @password: a password from gs_dkms_dup_new_password()
 * @cancellable: (nullable): a #GCancellable
 * @callback: called when the firmware was asked, or was not
 * @user_data: data for @callback
 *
 * Asks the firmware to trust the key of the modules DKMS builds, which the
 * person confirms with @password at the next start. They are asked for an
 * administrator's password first. Finish it with gs_dkms_enroll_finish().
 */
void
gs_dkms_enroll_async (const gchar         *password,
		      GCancellable        *cancellable,
		      GAsyncReadyCallback  callback,
		      gpointer             user_data)
{
	g_autoptr(GTask) task = NULL;

	g_return_if_fail (gs_dkms_password_is_valid (password));

	task = g_task_new (NULL, cancellable, callback, user_data);
	g_task_set_source_tag (task, gs_dkms_enroll_async);
	g_task_set_task_data (task, g_strdup (password), g_free);
	g_task_run_in_thread (task, gs_dkms_enroll_thread);
}

/**
 * gs_dkms_enroll_finish:
 * @result: the result of gs_dkms_enroll_async()
 * @error: return location for a #GError: %G_IO_ERROR_CANCELLED when the
 *    person closed the password window
 *
 * Returns: %TRUE if the firmware asks for the key at the next start
 */
gboolean
gs_dkms_enroll_finish (GAsyncResult  *result,
		       GError       **error)
{
	g_return_val_if_fail (g_task_is_valid (result, NULL), FALSE);
	g_return_val_if_fail (g_async_result_is_tagged (result, gs_dkms_enroll_async), FALSE);

	return g_task_propagate_boolean (G_TASK (result), error);
}

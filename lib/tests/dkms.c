/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <gio/gio.h>

#include "gs-dkms-private.h"

/* The answers of mokutil 0.7.2, as a user who is not root gets them. */
#define KEYRING_LINE "Failed to access kernel trusted keyring: Required key not available\n"

static void
test_secureboot_output (void)
{
	g_assert_true (gs_dkms_secureboot_enabled_from_output ("SecureBoot enabled\n"));
	g_assert_true (gs_dkms_secureboot_enabled_from_output ("SecureBoot enabled\nSecureBoot validation is disabled in shim\n"));
	g_assert_false (gs_dkms_secureboot_enabled_from_output ("SecureBoot disabled\n"));
	g_assert_false (gs_dkms_secureboot_enabled_from_output (""));
	g_assert_false (gs_dkms_secureboot_enabled_from_output (NULL));
}

static void
test_key_state_output (void)
{
	g_assert_cmpint (gs_dkms_key_state_from_output (GS_DKMS_KEY_FILENAME " is not enrolled\n"), ==,
			 GS_DKMS_KEY_STATE_NOT_ENROLLED);
	g_assert_cmpint (gs_dkms_key_state_from_output (KEYRING_LINE GS_DKMS_KEY_FILENAME " is not enrolled\n"), ==,
			 GS_DKMS_KEY_STATE_NOT_ENROLLED);
	g_assert_cmpint (gs_dkms_key_state_from_output (GS_DKMS_KEY_FILENAME " is already in the enrollment request\n"), ==,
			 GS_DKMS_KEY_STATE_PENDING);
	g_assert_cmpint (gs_dkms_key_state_from_output (GS_DKMS_KEY_FILENAME " is already enrolled\n"), ==,
			 GS_DKMS_KEY_STATE_ENROLLED);
	g_assert_cmpint (gs_dkms_key_state_from_output (GS_DKMS_KEY_FILENAME " is already in db\n"), ==,
			 GS_DKMS_KEY_STATE_ENROLLED);

	/* no key, so nothing to enrol */
	g_assert_cmpint (gs_dkms_key_state_from_output ("Failed to get file status, " GS_DKMS_KEY_FILENAME "\n"), ==,
			 GS_DKMS_KEY_STATE_NOT_NEEDED);
	g_assert_cmpint (gs_dkms_key_state_from_output (""), ==, GS_DKMS_KEY_STATE_NOT_NEEDED);
	g_assert_cmpint (gs_dkms_key_state_from_output (NULL), ==, GS_DKMS_KEY_STATE_NOT_NEEDED);
}

static void
test_password (void)
{
	g_assert_true (gs_dkms_password_is_valid ("1234"));
	g_assert_true (gs_dkms_password_is_valid ("9999"));
	g_assert_false (gs_dkms_password_is_valid (NULL));
	g_assert_false (gs_dkms_password_is_valid (""));
	g_assert_false (gs_dkms_password_is_valid ("123"));
	g_assert_false (gs_dkms_password_is_valid ("12345"));
	/* a zero is where the letter O is not far, and what is not a digit
	 * may not be where the firmware's keyboard has it */
	g_assert_false (gs_dkms_password_is_valid ("1204"));
	g_assert_false (gs_dkms_password_is_valid ("12a4"));
	g_assert_false (gs_dkms_password_is_valid ("1 34"));
	g_assert_false (gs_dkms_password_is_valid ("123\n"));

	for (guint i = 0; i < 200; i++) {
		g_autofree gchar *password = gs_dkms_dup_new_password ();

		g_assert_true (gs_dkms_password_is_valid (password));
	}
}

/* A directory which is all of PATH for a test, with stand-ins for the
 * programs the store runs. */
typedef struct {
	gchar		*dir;
	gchar		*old_path;
	GMainLoop	*loop;
	GsDkmsKeyState	 key_state;
	gboolean	 enrolled;
	GError		*error;
} Fixture;

static void
fixture_set_up (Fixture       *fixture,
		gconstpointer  test_data)
{
	g_autoptr(GError) local_error = NULL;

	fixture->dir = g_dir_make_tmp ("gs-dkms-test-XXXXXX", &local_error);
	g_assert_no_error (local_error);
	fixture->old_path = g_strdup (g_getenv ("PATH"));
	g_setenv ("PATH", fixture->dir, TRUE);
	fixture->loop = g_main_loop_new (NULL, FALSE);
}

static void
fixture_tear_down (Fixture       *fixture,
		   gconstpointer  test_data)
{
	const gchar *names[] = { "mokutil", "pkexec", "asked" };

	for (gsize i = 0; i < G_N_ELEMENTS (names); i++) {
		g_autofree gchar *filename = g_build_filename (fixture->dir, names[i], NULL);

		g_unlink (filename);
	}
	g_assert_cmpint (g_rmdir (fixture->dir), ==, 0);

	g_setenv ("PATH", fixture->old_path, TRUE);
	g_clear_pointer (&fixture->dir, g_free);
	g_clear_pointer (&fixture->old_path, g_free);
	g_clear_pointer (&fixture->loop, g_main_loop_unref);
	g_clear_error (&fixture->error);
}

/* A program @name of the fixture, which is a shell script of @body. */
static void
fixture_add_program (Fixture     *fixture,
		     const gchar *name,
		     const gchar *body)
{
	g_autofree gchar *filename = g_build_filename (fixture->dir, name, NULL);
	g_autofree gchar *script = g_strdup_printf ("#!/bin/sh\n%s\n", body);
	g_autoptr(GError) local_error = NULL;

	g_file_set_contents_full (filename, script, -1, G_FILE_SET_CONTENTS_NONE, 0700, &local_error);
	g_assert_no_error (local_error);
}

/* A mokutil which says Secure Boot is @secureboot and the key @key. */
static void
fixture_add_mokutil (Fixture     *fixture,
		     const gchar *secureboot,
		     const gchar *key)
{
	g_autofree gchar *body = NULL;

	body = g_strdup_printf ("case \"$1\" in\n"
				"--sb-state) echo 'SecureBoot %s' ;;\n"
				"--test-key) [ \"$2\" = %s ] || exit 1; echo \"$2 %s\" ;;\n"
				"*) exit 1 ;;\n"
				"esac",
				secureboot, GS_DKMS_KEY_FILENAME, key);
	fixture_add_program (fixture, "mokutil", body);
}

static void
key_state_cb (GObject      *source_object,
	      GAsyncResult *result,
	      gpointer      user_data)
{
	Fixture *fixture = user_data;

	fixture->key_state = gs_dkms_get_key_state_finish (result, &fixture->error);
	g_main_loop_quit (fixture->loop);
}

static GsDkmsKeyState
fixture_get_key_state (Fixture *fixture)
{
	gs_dkms_get_key_state_async (NULL, key_state_cb, fixture);
	g_main_loop_run (fixture->loop);
	g_assert_no_error (fixture->error);

	return fixture->key_state;
}

static void
test_key_state (Fixture       *fixture,
		gconstpointer  test_data)
{
	/* no mokutil: nothing can be enrolled, and nothing is wrong */
	g_assert_cmpint (fixture_get_key_state (fixture), ==, GS_DKMS_KEY_STATE_NOT_NEEDED);

	fixture_add_mokutil (fixture, "enabled", "is not enrolled");
	g_assert_cmpint (fixture_get_key_state (fixture), ==, GS_DKMS_KEY_STATE_NOT_ENROLLED);

	fixture_add_mokutil (fixture, "enabled", "is already in the enrollment request");
	g_assert_cmpint (fixture_get_key_state (fixture), ==, GS_DKMS_KEY_STATE_PENDING);

	fixture_add_mokutil (fixture, "enabled", "is already enrolled");
	g_assert_cmpint (fixture_get_key_state (fixture), ==, GS_DKMS_KEY_STATE_ENROLLED);

	/* with Secure Boot off the kernel loads the module as it is */
	fixture_add_mokutil (fixture, "disabled", "is not enrolled");
	g_assert_cmpint (fixture_get_key_state (fixture), ==, GS_DKMS_KEY_STATE_NOT_NEEDED);
}

static void
enroll_cb (GObject      *source_object,
	   GAsyncResult *result,
	   gpointer      user_data)
{
	Fixture *fixture = user_data;

	fixture->enrolled = gs_dkms_enroll_finish (result, &fixture->error);
	g_main_loop_quit (fixture->loop);
}

static gboolean
fixture_enroll (Fixture     *fixture,
		const gchar *password)
{
	g_clear_error (&fixture->error);
	gs_dkms_enroll_async (password, NULL, enroll_cb, fixture);
	g_main_loop_run (fixture->loop);

	return fixture->enrolled;
}

static void
test_enroll (Fixture       *fixture,
	     gconstpointer  test_data)
{
	g_autofree gchar *asked_filename = g_build_filename (fixture->dir, "asked", NULL);
	g_autofree gchar *body = NULL;
	g_autofree gchar *asked = NULL;
	g_autoptr(GError) local_error = NULL;

	/* pkexec is given the helper and nothing more, and the password on
	 * its input: an argument can be read by every user */
	body = g_strdup_printf ("read -r password\n"
				"echo \"$# $1 $password\" >'%s'",
				asked_filename);
	fixture_add_program (fixture, "pkexec", body);
	fixture_enroll (fixture, "1234");
	g_assert_no_error (fixture->error);
	g_assert_true (fixture->enrolled);
	g_file_get_contents (asked_filename, &asked, NULL, &local_error);
	g_assert_no_error (local_error);
	g_assert_cmpstr (asked, ==, "1 " LIBEXECDIR "/gnome-software-dkms-helper 1234\n");

	/* the person closed the password window */
	fixture_add_program (fixture, "pkexec", "exit 126");
	g_assert_false (fixture_enroll (fixture, "1234"));
	g_assert_error (fixture->error, G_IO_ERROR, G_IO_ERROR_CANCELLED);

	/* the helper says what went wrong */
	fixture_add_program (fixture, "pkexec", "echo 'mokutil did not take the key: no' >&2; exit 1");
	g_assert_false (fixture_enroll (fixture, "1234"));
	g_assert_error (fixture->error, G_IO_ERROR, G_IO_ERROR_FAILED);
	g_assert_cmpstr (fixture->error->message, ==, "mokutil did not take the key: no");
}

/* Runs the helper as this user, who is not root, with @password on its
 * input, for what it refuses before it looks at the key. */
static gint
run_helper (const gchar *argument,
	    const gchar *standard_input)
{
	g_autofree gchar *helper = g_test_build_filename (G_TEST_BUILT, "..", "gnome-software-dkms-helper", NULL);
	g_autoptr(GSubprocess) subprocess = NULL;
	g_autoptr(GError) local_error = NULL;

	subprocess = g_subprocess_new (G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
				       &local_error, helper, argument, NULL);
	g_assert_no_error (local_error);
	g_subprocess_communicate_utf8 (subprocess, standard_input, NULL, NULL, NULL, &local_error);
	g_assert_no_error (local_error);
	g_assert_true (g_subprocess_get_if_exited (subprocess));

	return g_subprocess_get_exit_status (subprocess);
}

static void
test_helper_refuses (void)
{
	/* an argument, whatever it is, with a password that would do */
	g_assert_cmpint (run_helper ("/etc/passwd", "1234\n"), ==, 2);
	g_assert_cmpint (run_helper ("--import", "1234\n"), ==, 2);

	/* what is not a password the store makes */
	g_assert_cmpint (run_helper (NULL, ""), ==, 2);
	g_assert_cmpint (run_helper (NULL, "123\n"), ==, 2);
	g_assert_cmpint (run_helper (NULL, "12345\n"), ==, 2);
	g_assert_cmpint (run_helper (NULL, "1204\n"), ==, 2);
	g_assert_cmpint (run_helper (NULL, "abcd\n"), ==, 2);
	g_assert_cmpint (run_helper (NULL, "1234 --root-pw\n"), ==, 2);
	g_assert_cmpint (run_helper (NULL, "1234\n1234\n"), ==, 2);
}

int
main (int argc, char **argv)
{
	g_test_init (&argc, &argv, NULL);

	g_test_add_func ("/gnome-software/lib/dkms/secureboot-output", test_secureboot_output);
	g_test_add_func ("/gnome-software/lib/dkms/key-state-output", test_key_state_output);
	g_test_add_func ("/gnome-software/lib/dkms/password", test_password);
	g_test_add ("/gnome-software/lib/dkms/key-state", Fixture, NULL,
		    fixture_set_up, test_key_state, fixture_tear_down);
	g_test_add ("/gnome-software/lib/dkms/enroll", Fixture, NULL,
		    fixture_set_up, test_enroll, fixture_tear_down);
	g_test_add_func ("/gnome-software/lib/dkms/helper-refuses", test_helper_refuses);

	return g_test_run ();
}

/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include <glib/gstdio.h>
#include <libsoup/soup.h>

#include "gnome-software-private.h"
#include "gs-test.h"

#define FILE_ETAG "\"test-etag\""
#define FILE_CONTENT "downloaded content"

/* How long each call of a #TestSlowFile which reads or writes the disk takes */
#define SLOW_CALL_USEC (200 * G_TIME_SPAN_MILLISECOND)

/* An HTTP server which runs in its own thread, so that it answers while the
 * thread of the test is busy. */
typedef struct {
	GThread *thread;
	GMainContext *context;
	GMainLoop *loop;
	SoupServer *server;
	gchar *base_uri;

	GMutex mutex;
	GCond cond;

	/* atomic */
	gint n_requests;
	gint n_not_modified;
	gint n_if_none_match;
	gint n_if_modified_since;
} TestServer;

static void
server_cb (SoupServer        *soup_server,
           SoupServerMessage *msg,
           const char        *path,
           GHashTable        *query,
           gpointer           user_data)
{
	TestServer *server = user_data;
	SoupMessageHeaders *request_headers = soup_server_message_get_request_headers (msg);
	gboolean etag_matches;
	gboolean if_modified_since;

	g_atomic_int_inc (&server->n_requests);

	etag_matches = g_strcmp0 (soup_message_headers_get_one (request_headers, "If-None-Match"), FILE_ETAG) == 0;
	if_modified_since = soup_message_headers_get_one (request_headers, "If-Modified-Since") != NULL;

	if (etag_matches)
		g_atomic_int_inc (&server->n_if_none_match);
	if (if_modified_since)
		g_atomic_int_inc (&server->n_if_modified_since);

	if (etag_matches || if_modified_since) {
		g_atomic_int_inc (&server->n_not_modified);
		soup_server_message_set_status (msg, SOUP_STATUS_NOT_MODIFIED, NULL);
		return;
	}

	soup_message_headers_replace (soup_server_message_get_response_headers (msg), "ETag", FILE_ETAG);
	soup_server_message_set_status (msg, SOUP_STATUS_OK, NULL);
	soup_server_message_set_response (msg, "text/plain", SOUP_MEMORY_STATIC,
					  FILE_CONTENT, strlen (FILE_CONTENT));
}

static gpointer
server_thread_cb (gpointer user_data)
{
	TestServer *server = user_data;
	g_autoptr(GMainContextPusher) pusher = g_main_context_pusher_new (server->context);
	g_autoptr(GError) local_error = NULL;
	GSList *uris;

	server->server = soup_server_new (NULL, NULL);
	soup_server_add_handler (server->server, NULL, server_cb, server, NULL);
	soup_server_listen_local (server->server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &local_error);
	g_assert_no_error (local_error);

	uris = soup_server_get_uris (server->server);
	g_mutex_lock (&server->mutex);
	server->base_uri = g_uri_to_string (uris->data);
	g_cond_signal (&server->cond);
	g_mutex_unlock (&server->mutex);
	g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);

	g_main_loop_run (server->loop);

	g_clear_object (&server->server);

	return NULL;
}

static TestServer *
test_server_new (void)
{
	TestServer *server = g_new0 (TestServer, 1);

	g_mutex_init (&server->mutex);
	g_cond_init (&server->cond);
	server->context = g_main_context_new ();
	server->loop = g_main_loop_new (server->context, FALSE);
	server->thread = g_thread_new ("test-server", server_thread_cb, server);

	g_mutex_lock (&server->mutex);
	while (server->base_uri == NULL)
		g_cond_wait (&server->cond, &server->mutex);
	g_mutex_unlock (&server->mutex);

	return server;
}

static gboolean
quit_loop_cb (gpointer user_data)
{
	g_main_loop_quit (user_data);
	return G_SOURCE_REMOVE;
}

static void
test_server_free (TestServer *server)
{
	g_main_context_invoke (server->context, quit_loop_cb, server->loop);
	g_thread_join (server->thread);

	g_main_loop_unref (server->loop);
	g_main_context_unref (server->context);
	g_free (server->base_uri);
	g_cond_clear (&server->cond);
	g_mutex_clear (&server->mutex);
	g_free (server);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (TestServer, test_server_free)

/* A file on the disk whose directory is slow: making a directory, reading the
 * attributes of a file and writing one each take %SLOW_CALL_USEC, as they may
 * on a disk which is busy or asleep, or on a network file system. It counts
 * those calls, and the ones made on the thread which runs the main loop. */
#define TEST_TYPE_SLOW_FILE (test_slow_file_get_type ())
G_DECLARE_FINAL_TYPE (TestSlowFile, test_slow_file, TEST, SLOW_FILE, GObject)

struct _TestSlowFile {
	GObject parent_instance;
	GFile *file;  /* (owned) */
};

static GThread *main_thread = NULL;
static gint n_slow_calls = 0;  /* atomic */
static gint n_slow_calls_on_main_thread = 0;  /* atomic */

static void test_slow_file_iface_init (GFileIface *iface);

G_DEFINE_TYPE_WITH_CODE (TestSlowFile, test_slow_file, G_TYPE_OBJECT,
			 G_IMPLEMENT_INTERFACE (G_TYPE_FILE, test_slow_file_iface_init))

static GFile *
test_slow_file_new (GFile *file)
{
	TestSlowFile *self = g_object_new (TEST_TYPE_SLOW_FILE, NULL);

	self->file = g_object_ref (file);

	return G_FILE (self);
}

static void
slow_call (void)
{
	g_atomic_int_inc (&n_slow_calls);
	if (g_thread_self () == main_thread)
		g_atomic_int_inc (&n_slow_calls_on_main_thread);

	g_usleep (SLOW_CALL_USEC);
}

static GFile *
test_slow_file_dup (GFile *file)
{
	return test_slow_file_new (TEST_SLOW_FILE (file)->file);
}

static guint
test_slow_file_hash (GFile *file)
{
	return g_file_hash (TEST_SLOW_FILE (file)->file);
}

static gboolean
test_slow_file_equal (GFile *file1,
                      GFile *file2)
{
	return g_file_equal (TEST_SLOW_FILE (file1)->file, TEST_SLOW_FILE (file2)->file);
}

static gboolean
test_slow_file_is_native (GFile *file)
{
	return TRUE;
}

static char *
test_slow_file_get_basename (GFile *file)
{
	return g_file_get_basename (TEST_SLOW_FILE (file)->file);
}

static char *
test_slow_file_get_path (GFile *file)
{
	return g_file_get_path (TEST_SLOW_FILE (file)->file);
}

static char *
test_slow_file_get_uri (GFile *file)
{
	return g_file_get_uri (TEST_SLOW_FILE (file)->file);
}

static char *
test_slow_file_get_parse_name (GFile *file)
{
	return g_file_get_parse_name (TEST_SLOW_FILE (file)->file);
}

static GFile *
test_slow_file_get_parent (GFile *file)
{
	g_autoptr(GFile) parent = g_file_get_parent (TEST_SLOW_FILE (file)->file);

	return (parent != NULL) ? test_slow_file_new (parent) : NULL;
}

static gboolean
test_slow_file_make_directory (GFile         *file,
                               GCancellable  *cancellable,
                               GError       **error)
{
	slow_call ();
	return g_file_make_directory (TEST_SLOW_FILE (file)->file, cancellable, error);
}

static GFileInfo *
test_slow_file_query_info (GFile                *file,
                           const char           *attributes,
                           GFileQueryInfoFlags   flags,
                           GCancellable         *cancellable,
                           GError              **error)
{
	slow_call ();
	return g_file_query_info (TEST_SLOW_FILE (file)->file, attributes, flags, cancellable, error);
}

static gboolean
test_slow_file_set_attribute (GFile                *file,
                              const char           *attribute,
                              GFileAttributeType    type,
                              gpointer              value_p,
                              GFileQueryInfoFlags   flags,
                              GCancellable         *cancellable,
                              GError              **error)
{
	slow_call ();
	return g_file_set_attribute (TEST_SLOW_FILE (file)->file, attribute, type, value_p, flags, cancellable, error);
}

/* GIO calls this one in a thread of its own for g_file_replace_async() */
static GFileOutputStream *
test_slow_file_replace (GFile             *file,
                        const char        *etag,
                        gboolean           make_backup,
                        GFileCreateFlags   flags,
                        GCancellable      *cancellable,
                        GError           **error)
{
	return g_file_replace (TEST_SLOW_FILE (file)->file, etag, make_backup, flags, cancellable, error);
}

static void
test_slow_file_finalize (GObject *object)
{
	TestSlowFile *self = TEST_SLOW_FILE (object);

	g_clear_object (&self->file);

	G_OBJECT_CLASS (test_slow_file_parent_class)->finalize (object);
}

static void
test_slow_file_class_init (TestSlowFileClass *klass)
{
	G_OBJECT_CLASS (klass)->finalize = test_slow_file_finalize;
}

static void
test_slow_file_iface_init (GFileIface *iface)
{
	iface->dup = test_slow_file_dup;
	iface->hash = test_slow_file_hash;
	iface->equal = test_slow_file_equal;
	iface->is_native = test_slow_file_is_native;
	iface->get_basename = test_slow_file_get_basename;
	iface->get_path = test_slow_file_get_path;
	iface->get_uri = test_slow_file_get_uri;
	iface->get_parse_name = test_slow_file_get_parse_name;
	iface->get_parent = test_slow_file_get_parent;
	iface->make_directory = test_slow_file_make_directory;
	iface->query_info = test_slow_file_query_info;
	iface->set_attribute = test_slow_file_set_attribute;
	iface->replace = test_slow_file_replace;
}

static void
test_slow_file_init (TestSlowFile *self)
{
}

/* Measures the longest time the main loop went without running. */
typedef struct {
	GSource *source;  /* (owned) */
	gint64 last_run_usec;
	gint64 longest_stall_usec;
} Watchdog;

static gboolean
watchdog_cb (gpointer user_data)
{
	Watchdog *watchdog = user_data;
	gint64 now_usec = g_get_monotonic_time ();

	watchdog->longest_stall_usec = MAX (watchdog->longest_stall_usec, now_usec - watchdog->last_run_usec);
	watchdog->last_run_usec = now_usec;

	return G_SOURCE_CONTINUE;
}

static void
watchdog_start (Watchdog *watchdog)
{
	watchdog->source = g_timeout_source_new (5);
	g_source_set_priority (watchdog->source, G_PRIORITY_HIGH);
	g_source_set_callback (watchdog->source, watchdog_cb, watchdog, NULL);
	g_source_attach (watchdog->source, NULL);
	watchdog->longest_stall_usec = 0;
	watchdog->last_run_usec = g_get_monotonic_time ();
}

static gint64
watchdog_stop (Watchdog *watchdog)
{
	watchdog_cb (watchdog);
	g_source_destroy (watchdog->source);
	g_clear_pointer (&watchdog->source, g_source_unref);

	return watchdog->longest_stall_usec;
}

static void
async_result_cb (GObject      *source_object,
                 GAsyncResult *result,
                 gpointer      user_data)
{
	GAsyncResult **result_out = user_data;

	*result_out = g_object_ref (result);
}

static gchar *
test_server_get_uri (TestServer  *server,
                     const gchar *path)
{
	return g_uri_resolve_relative (server->base_uri, path, G_URI_FLAGS_NONE, NULL);
}

static GFile *
get_output_file (const gchar *path)
{
	g_autofree gchar *filename = g_build_filename (g_getenv ("GS_TEST_CACHEDIR"), path, NULL);

	return g_file_new_for_path (filename);
}

static void
assert_file_content (GFile       *file,
                     const gchar *expected_content)
{
	g_autofree gchar *content = NULL;
	g_autoptr(GError) local_error = NULL;

	g_file_load_contents (file, NULL, &content, NULL, NULL, &local_error);
	g_assert_no_error (local_error);
	g_assert_cmpstr (content, ==, expected_content);
}

/* Whether the files of the test can keep an ETag, which needs extended
 * attributes of the user. */
static gboolean
output_files_keep_etag (void)
{
	g_autoptr(GFile) file = get_output_file ("etag-probe");
	g_autoptr(GError) local_error = NULL;
	gboolean kept;

	g_file_replace_contents (file, "", 0, NULL, FALSE, G_FILE_CREATE_NONE, NULL, NULL, &local_error);
	g_assert_no_error (local_error);
	kept = gs_utils_set_file_etag (file, FILE_ETAG, NULL);
	g_file_delete (file, NULL, NULL);

	return kept;
}

/* The directory is made, and the old ETag read and the new one written, with
 * calls which block until the disk answers. None of them may be made on the
 * thread which called gs_download_file_async(), which for the videos among
 * the screenshots, the ratings and a .flatpakref link is the one which draws
 * the window. */
static void
test_download_file_main_thread (void)
{
	g_autoptr(TestServer) server = test_server_new ();
	g_autoptr(SoupSession) soup_session = soup_session_new ();
	g_autofree gchar *uri = test_server_get_uri (server, "/slow-disk.txt");
	g_autoptr(GFile) local_file = get_output_file ("slow-disk/file.txt");
	g_autoptr(GFile) output_file = test_slow_file_new (local_file);
	g_autoptr(GAsyncResult) result = NULL;
	g_autoptr(GError) local_error = NULL;
	Watchdog watchdog = { NULL, };
	gint64 longest_stall_usec;
	gboolean ret;

	g_atomic_int_set (&n_slow_calls, 0);
	g_atomic_int_set (&n_slow_calls_on_main_thread, 0);

	/* the directory does not exist and nothing was downloaded before */
	watchdog_start (&watchdog);
	gs_download_file_async (soup_session, uri, output_file, G_PRIORITY_DEFAULT, NULL, NULL,
				NULL, async_result_cb, &result);
	while (result == NULL)
		g_main_context_iteration (NULL, TRUE);
	longest_stall_usec = watchdog_stop (&watchdog);

	ret = gs_download_file_finish (soup_session, result, &local_error);
	g_assert_no_error (local_error);
	g_assert_true (ret);
	assert_file_content (local_file, FILE_CONTENT);

	g_test_message ("First download: %d slow calls, %d of them on the main thread; "
			"the main loop did not run for %" G_GINT64_FORMAT " ms at most",
			g_atomic_int_get (&n_slow_calls),
			g_atomic_int_get (&n_slow_calls_on_main_thread),
			longest_stall_usec / G_TIME_SPAN_MILLISECOND);

	/* one directory made, the old ETag read and the new one written */
	g_assert_cmpint (g_atomic_int_get (&n_slow_calls), ==, 3);
	g_assert_cmpint (g_atomic_int_get (&n_slow_calls_on_main_thread), ==, 0);
	g_assert_cmpint (longest_stall_usec, <, SLOW_CALL_USEC);

	/* the directory exists and the file is up to date */
	g_clear_object (&result);
	g_atomic_int_set (&n_slow_calls, 0);

	watchdog_start (&watchdog);
	gs_download_file_async (soup_session, uri, output_file, G_PRIORITY_DEFAULT, NULL, NULL,
				NULL, async_result_cb, &result);
	while (result == NULL)
		g_main_context_iteration (NULL, TRUE);
	longest_stall_usec = watchdog_stop (&watchdog);

	ret = gs_download_file_finish (soup_session, result, &local_error);
	g_assert_error (local_error, GS_DOWNLOAD_ERROR, GS_DOWNLOAD_ERROR_NOT_MODIFIED);
	g_assert_false (ret);
	assert_file_content (local_file, FILE_CONTENT);

	g_test_message ("Second download: %d slow calls, %d of them on the main thread; "
			"the main loop did not run for %" G_GINT64_FORMAT " ms at most",
			g_atomic_int_get (&n_slow_calls),
			g_atomic_int_get (&n_slow_calls_on_main_thread),
			longest_stall_usec / G_TIME_SPAN_MILLISECOND);

	g_assert_cmpint (g_atomic_int_get (&n_slow_calls), ==, 2);
	g_assert_cmpint (g_atomic_int_get (&n_slow_calls_on_main_thread), ==, 0);
	g_assert_cmpint (longest_stall_usec, <, SLOW_CALL_USEC);
}

/* A file is downloaded into a directory which may not exist, and is not
 * downloaded again while the server has the same one. */
static void
test_download_file_cache (void)
{
	g_autoptr(TestServer) server = test_server_new ();
	g_autoptr(SoupSession) soup_session = soup_session_new ();
	g_autofree gchar *uri = test_server_get_uri (server, "/cache.txt");
	g_autoptr(GFile) output_file = get_output_file ("cache/a/b/file.txt");
	gboolean keeps_etag = output_files_keep_etag ();
	g_autoptr(GAsyncResult) result = NULL;
	g_autofree gchar *etag = NULL;
	g_autoptr(GError) local_error = NULL;
	gboolean ret;

	gs_download_file_async (soup_session, uri, output_file, G_PRIORITY_DEFAULT, NULL, NULL,
				NULL, async_result_cb, &result);

	/* the callback is not called before the function returns */
	g_assert_null (result);
	while (result == NULL)
		g_main_context_iteration (NULL, TRUE);

	ret = gs_download_file_finish (soup_session, result, &local_error);
	g_assert_no_error (local_error);
	g_assert_true (ret);
	assert_file_content (output_file, FILE_CONTENT);
	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 1);
	g_assert_cmpint (g_atomic_int_get (&server->n_not_modified), ==, 0);

	/* the ETag of the server is kept with the file by the time the
	 * callback is called */
	etag = gs_utils_get_file_etag (output_file, NULL, NULL);
	if (keeps_etag)
		g_assert_cmpstr (etag, ==, FILE_ETAG);
	else
		g_test_message ("The files of the test keep no extended attributes: ETag not checked");

	/* the second request carries the ETag of the file, or its date when
	 * it has none, and the server answers that it has nothing new */
	g_clear_object (&result);
	gs_download_file_async (soup_session, uri, output_file, G_PRIORITY_DEFAULT, NULL, NULL,
				NULL, async_result_cb, &result);
	while (result == NULL)
		g_main_context_iteration (NULL, TRUE);

	ret = gs_download_file_finish (soup_session, result, &local_error);
	g_assert_error (local_error, GS_DOWNLOAD_ERROR, GS_DOWNLOAD_ERROR_NOT_MODIFIED);
	g_assert_false (ret);
	g_clear_error (&local_error);
	assert_file_content (output_file, FILE_CONTENT);
	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 2);
	g_assert_cmpint (g_atomic_int_get (&server->n_not_modified), ==, 1);
	g_assert_cmpint (g_atomic_int_get (&server->n_if_none_match), ==, keeps_etag ? 1 : 0);
	g_assert_cmpint (g_atomic_int_get (&server->n_if_modified_since), ==, keeps_etag ? 0 : 1);

	/* without an ETag, the third one carries the date */
	gs_utils_set_file_etag (output_file, NULL, NULL);
	g_atomic_int_set (&server->n_if_modified_since, 0);

	g_clear_object (&result);
	gs_download_file_async (soup_session, uri, output_file, G_PRIORITY_DEFAULT, NULL, NULL,
				NULL, async_result_cb, &result);
	while (result == NULL)
		g_main_context_iteration (NULL, TRUE);

	ret = gs_download_file_finish (soup_session, result, &local_error);
	g_assert_error (local_error, GS_DOWNLOAD_ERROR, GS_DOWNLOAD_ERROR_NOT_MODIFIED);
	g_assert_false (ret);
	assert_file_content (output_file, FILE_CONTENT);
	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 3);
	g_assert_cmpint (g_atomic_int_get (&server->n_not_modified), ==, 2);
	g_assert_cmpint (g_atomic_int_get (&server->n_if_modified_since), ==, 1);
}

/* A directory which cannot be made is an error, reported as it is, and
 * nothing is asked of the server. */
static void
test_download_file_directory_error (void)
{
	g_autoptr(TestServer) server = test_server_new ();
	g_autoptr(SoupSession) soup_session = soup_session_new ();
	g_autofree gchar *uri = test_server_get_uri (server, "/error.txt");
	g_autoptr(GFile) not_a_directory = get_output_file ("not-a-directory");
	g_autoptr(GFile) output_file = get_output_file ("not-a-directory/file.txt");
	g_autoptr(GAsyncResult) result = NULL;
	g_autoptr(GError) local_error = NULL;
	gboolean ret;

	g_file_replace_contents (not_a_directory, "", 0, NULL, FALSE, G_FILE_CREATE_NONE, NULL, NULL, &local_error);
	g_assert_no_error (local_error);

	gs_download_file_async (soup_session, uri, output_file, G_PRIORITY_DEFAULT, NULL, NULL,
				NULL, async_result_cb, &result);
	g_assert_null (result);
	while (result == NULL)
		g_main_context_iteration (NULL, TRUE);

	ret = gs_download_file_finish (soup_session, result, &local_error);
	g_assert_error (local_error, G_IO_ERROR, G_IO_ERROR_NOT_DIRECTORY);
	g_assert_false (ret);
	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 0);
}

/* A download cancelled before it starts makes no directory and asks nothing
 * of the server. */
static void
test_download_file_cancelled (void)
{
	g_autoptr(TestServer) server = test_server_new ();
	g_autoptr(SoupSession) soup_session = soup_session_new ();
	g_autofree gchar *uri = test_server_get_uri (server, "/cancelled.txt");
	g_autoptr(GFile) directory = get_output_file ("cancelled");
	g_autoptr(GFile) output_file = get_output_file ("cancelled/file.txt");
	g_autoptr(GCancellable) cancellable = g_cancellable_new ();
	g_autoptr(GAsyncResult) result = NULL;
	g_autoptr(GError) local_error = NULL;
	gboolean ret;

	g_cancellable_cancel (cancellable);

	gs_download_file_async (soup_session, uri, output_file, G_PRIORITY_DEFAULT, NULL, NULL,
				cancellable, async_result_cb, &result);
	g_assert_null (result);
	while (result == NULL)
		g_main_context_iteration (NULL, TRUE);

	ret = gs_download_file_finish (soup_session, result, &local_error);
	g_assert_error (local_error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
	g_assert_false (ret);
	g_assert_false (g_file_query_exists (directory, NULL));
	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 0);
}

static void
context_result_cb (GObject      *source_object,
                   GAsyncResult *result,
                   gpointer      user_data)
{
	/* in the context the download was started in, not in the default one */
	g_assert_true (g_main_context_is_owner (g_main_context_get_thread_default ()));
	g_assert_true (g_main_context_get_thread_default () != g_main_context_default ());

	async_result_cb (source_object, result, user_data);
}

/* The callback is called in the main context which was the default of the
 * thread when the download started, as the Flatpak plugin needs for the ones
 * it starts. */
static void
test_download_file_context (void)
{
	g_autoptr(TestServer) server = test_server_new ();
	g_autoptr(GMainContext) context = g_main_context_new ();
	g_autoptr(SoupSession) soup_session = NULL;
	g_autofree gchar *uri = test_server_get_uri (server, "/context.txt");
	g_autoptr(GFile) output_file = get_output_file ("context/file.txt");
	g_autoptr(GAsyncResult) result = NULL;
	g_autoptr(GError) local_error = NULL;
	gboolean ret;

	g_main_context_push_thread_default (context);

	soup_session = soup_session_new ();
	gs_download_file_async (soup_session, uri, output_file, G_PRIORITY_DEFAULT, NULL, NULL,
				NULL, context_result_cb, &result);
	while (result == NULL)
		g_main_context_iteration (context, TRUE);

	ret = gs_download_file_finish (soup_session, result, &local_error);
	g_assert_no_error (local_error);
	g_assert_true (ret);
	assert_file_content (output_file, FILE_CONTENT);

	g_clear_object (&soup_session);
	g_main_context_pop_thread_default (context);
}

int
main (int argc, char **argv)
{
	g_autofree gchar *cache_dir = NULL;
	g_autoptr(GError) local_error = NULL;
	int retval;

	gs_test_init (&argc, &argv);

	main_thread = g_thread_self ();

	cache_dir = g_dir_make_tmp ("gs-download-file-XXXXXX", &local_error);
	g_assert_no_error (local_error);
	g_setenv ("GS_TEST_CACHEDIR", cache_dir, TRUE);

	g_test_add_func ("/download-file/main-thread", test_download_file_main_thread);
	g_test_add_func ("/download-file/cache", test_download_file_cache);
	g_test_add_func ("/download-file/directory-error", test_download_file_directory_error);
	g_test_add_func ("/download-file/cancelled", test_download_file_cancelled);
	g_test_add_func ("/download-file/context", test_download_file_context);

	retval = g_test_run ();

	gs_utils_rmtree (cache_dir, NULL);

	return retval;
}

/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include "gnome-software-private.h"
#include "gs-msg.h"
#include "gs-store.h"

/* What the runner posts to the store, which the tests read instead of a
 * commit: a frame reduces several reports at once. */
static void test_store_post (GsStore *store,
			     GsMsg   *msg);

#define gs_store_post test_store_post
#include "../gs-store-runner.c"
#undef gs_store_post

#define JOB_ID 7

static GString *posts = NULL;	/* (owned) */

static void
add_progress (GString  *string,
	      guint     progress,
	      gboolean  allow_cancel)
{
	if (progress == GS_OP_PROGRESS_UNKNOWN)
		g_string_append (string, "unknown");
	else
		g_string_append_printf (string, "%u%%", progress);
	g_string_append (string, allow_cancel ? " " : ":no-cancel ");
}

static void
test_store_post (GsStore *store,
		 GsMsg   *msg)
{
	g_assert_cmpuint (msg->job.job_id, ==, JOB_ID);
	g_assert_cmpstr (msg->job.key, ==, "proxy");

	switch (msg->type) {
	case GS_MSG_JOB_OP_STARTED:
		g_string_append_printf (posts, "start:%u ", msg->job.op_type);
		break;
	case GS_MSG_JOB_PROGRESS:
		add_progress (posts, msg->job.progress, msg->job.allow_cancel);
		break;
	case GS_MSG_JOB_OP_DONE:
		g_string_append_printf (posts, "done:%s ",
					gs_app_state_to_string (msg->job.facts->install->presence));
		break;
	default:
		g_assert_not_reached ();
	}
	gs_msg_unref (msg);
}

static void
assert_posts (const gchar *expected)
{
	g_assert_cmpstr (posts->str, ==, expected);
	g_string_truncate (posts, 0);
}

/* A proxy app with its related apps, observed by the runner */
typedef struct {
	GsStore		*store;		/* (owned) */
	GsApp		*proxy;		/* (owned) */
	GPtrArray	*apps;		/* (owned) (element-type GsApp), the related ones */
	GArray		*observations;	/* (owned) (element-type Observation) */
	GPtrArray	*groups;	/* (owned) (element-type ProxyGroup) */
} Fixture;

static void
fixture_init (Fixture *f,
	      guint    n_related)
{
	g_autoptr(GHashTable) observed = g_hash_table_new (NULL, NULL);
	g_autoptr(GRefString) key = g_ref_string_new ("proxy");

	posts = g_string_new (NULL);
	f->store = gs_store_new ();
	f->proxy = gs_app_new ("org.gnome.Software.OsUpdate");
	gs_app_add_quirk (f->proxy, GS_APP_QUIRK_IS_PROXY);
	gs_app_set_state (f->proxy, GS_APP_STATE_UPDATABLE_LIVE);
	f->apps = g_ptr_array_new_with_free_func (g_object_unref);
	for (guint i = 0; i < n_related; i++) {
		g_autofree gchar *id = g_strdup_printf ("package-%u", i);
		GsApp *app = gs_app_new (id);

		gs_app_set_state (app, GS_APP_STATE_UPDATABLE_LIVE);
		gs_app_set_allow_cancel (app, TRUE);
		gs_app_add_related (f->proxy, app);
		g_ptr_array_add (f->apps, app);
	}
	f->observations = g_array_new (FALSE, FALSE, sizeof (Observation));
	g_array_set_clear_func (f->observations, (GDestroyNotify) observation_clear);
	f->groups = g_ptr_array_new_with_free_func ((GDestroyNotify) proxy_group_unref);
	g_hash_table_add (observed, f->proxy);
	observe_proxy (f->store, JOB_ID, key, f->proxy, observed, f->observations, f->groups);
	g_assert_cmpuint (f->groups->len, ==, 1);
}

static void
fixture_clear (Fixture *f)
{
	g_array_unref (f->observations);
	g_ptr_array_unref (f->groups);
	g_ptr_array_unref (f->apps);
	g_object_unref (f->proxy);
	g_object_unref (f->store);
	g_string_free (posts, TRUE);
	posts = NULL;
}

/* Packages which are installed one after the other, as the dummy plugin does */
static void
test_proxy_one_by_one (void)
{
	Fixture f;
	GsApp *app;

	fixture_init (&f, 3);

	app = g_ptr_array_index (f.apps, 0);
	gs_app_set_state (app, GS_APP_STATE_INSTALLING);
	assert_posts ("start:0 unknown ");
	gs_app_set_progress (app, 0);
	assert_posts ("0% ");
	/* rounded down, and posted once */
	gs_app_set_progress (app, 50);
	assert_posts ("16% ");
	gs_app_set_progress (app, 53);
	assert_posts ("17% ");
	gs_app_set_progress (app, 51);
	assert_posts ("");
	gs_app_set_progress (app, 53);
	assert_posts ("");
	/* ended, it counts as complete with the next report */
	gs_app_set_state (app, GS_APP_STATE_INSTALLED);
	assert_posts ("");

	app = g_ptr_array_index (f.apps, 1);
	gs_app_set_state (app, GS_APP_STATE_INSTALLING);
	assert_posts ("33% ");
	gs_app_set_progress (app, 100);
	assert_posts ("66% ");
	gs_app_set_state (app, GS_APP_STATE_INSTALLED);

	app = g_ptr_array_index (f.apps, 2);
	gs_app_set_state (app, GS_APP_STATE_INSTALLING);
	assert_posts ("");
	gs_app_set_progress (app, 99);
	assert_posts ("99% ");
	gs_app_set_state (app, GS_APP_STATE_INSTALLED);
	assert_posts ("done:installed ");

	/* the end of the job has nothing left to end */
	proxy_group_job_ended (g_ptr_array_index (f.groups, 0));
	assert_posts ("");

	fixture_clear (&f);
}

/* Packages which one transaction handles together, as PackageKit does, with
 * a download, then the install */
static void
test_proxy_together (void)
{
	Fixture f;
	GsApp *a, *b;

	fixture_init (&f, 2);
	a = g_ptr_array_index (f.apps, 0);
	b = g_ptr_array_index (f.apps, 1);

	gs_app_set_state (a, GS_APP_STATE_DOWNLOADING);
	gs_app_set_state (b, GS_APP_STATE_DOWNLOADING);
	assert_posts ("start:2 unknown ");
	gs_app_set_progress (a, 30);
	gs_app_set_progress (b, 30);
	assert_posts ("15% 30% ");
	/* no progress of its own counts as none made */
	gs_app_set_progress (a, GS_APP_PROGRESS_UNKNOWN);
	assert_posts ("15% ");
	gs_app_set_allow_cancel (b, FALSE);
	assert_posts ("15%:no-cancel ");
	gs_app_set_allow_cancel (b, TRUE);
	assert_posts ("15% ");
	/* still updatable once downloaded, so the proxy is as well */
	gs_app_set_state (a, GS_APP_STATE_UPDATABLE);
	assert_posts ("");
	gs_app_set_state (b, GS_APP_STATE_UPDATABLE);
	assert_posts ("done:updatable-live ");

	/* a new operation, which has nothing of the one before */
	gs_app_set_progress (a, GS_APP_PROGRESS_UNKNOWN);
	gs_app_set_progress (b, GS_APP_PROGRESS_UNKNOWN);
	gs_app_set_state (a, GS_APP_STATE_INSTALLING);
	assert_posts ("start:0 unknown ");
	gs_app_set_progress (a, 40);
	assert_posts ("20% ");

	/* one which failed recovers its state without an end, and the other
	 * never ran: the end of the job ends the operation */
	gs_app_set_state_recover (a);
	assert_posts ("0% ");
	proxy_group_job_ended (g_ptr_array_index (f.groups, 0));
	assert_posts ("done:updatable-live ");

	/* the proxy counts once it runs itself */
	gs_app_set_state (b, GS_APP_STATE_INSTALLING);
	gs_app_set_progress (b, 60);
	assert_posts ("start:0 unknown 30% ");
	gs_app_set_allow_cancel (f.proxy, TRUE);
	gs_app_set_state (f.proxy, GS_APP_STATE_INSTALLING);
	assert_posts ("20% ");
	gs_app_set_progress (f.proxy, 100);
	assert_posts ("53% ");

	fixture_clear (&f);
}

/* What the posts must be: the average, added up over all the members for
 * each report */
typedef struct {
	MemberOp	 members[16];
	guint		 n_members;
	gboolean	 started;
	gboolean	 known;
	gboolean	 posted;
	guint		 posted_progress;
	gboolean	 posted_allow_cancel;
	GString		*posts;		/* (owned) */
} Model;

static void
model_end (Model *m)
{
	gboolean installed = m->n_members > 1 && m->members[0].status == MEMBER_IDLE;

	for (guint i = 1; i < m->n_members; i++) {
		if (m->members[i].status != MEMBER_ENDED ||
		    (m->members[i].end_state != GS_APP_STATE_INSTALLED &&
		     m->members[i].end_state != GS_APP_STATE_UNKNOWN))
			installed = FALSE;
	}
	g_string_append_printf (m->posts, "done:%s ", installed ? "installed" : "updatable-live");
	for (guint i = 0; i < m->n_members; i++)
		m->members[i].status = MEMBER_IDLE;
	m->started = m->known = m->posted = FALSE;
}

static void
model_report (Model      *m,
	      guint       index,
	      GsAppState  state,
	      guint       progress,
	      gboolean    allow_cancel)
{
	MemberOp *op = &m->members[index];
	guint sum = 0, n = 0, average;

	if (!state_is_operation (state)) {
		if (op->status != MEMBER_RUNNING)
			return;
		op->status = MEMBER_ENDED;
		op->end_state = state;
		for (guint i = 0; i < m->n_members; i++) {
			if (m->members[i].status == MEMBER_RUNNING ||
			    (i > 0 && m->members[i].status != MEMBER_ENDED))
				return;
		}
		model_end (m);
		return;
	}

	op->status = MEMBER_RUNNING;
	op->progress = progress;
	if (!m->started)
		g_string_append_printf (m->posts, "start:%u ", op_type_for_state (state));
	m->started = TRUE;
	if (progress != GS_APP_PROGRESS_UNKNOWN)
		m->known = TRUE;

	for (guint i = 0; i < m->n_members; i++) {
		if (i == 0 && m->members[i].status == MEMBER_IDLE)
			continue;
		n++;
		if (m->members[i].status == MEMBER_ENDED)
			sum += 100;
		else if (m->members[i].status == MEMBER_RUNNING &&
			 m->members[i].progress != GS_APP_PROGRESS_UNKNOWN)
			sum += MIN (m->members[i].progress, 100);
	}
	average = m->known ? sum / n : GS_OP_PROGRESS_UNKNOWN;
	if (m->posted && m->posted_progress == average && m->posted_allow_cancel == allow_cancel)
		return;
	m->posted = TRUE;
	m->posted_progress = average;
	m->posted_allow_cancel = allow_cancel;
	add_progress (m->posts, average, allow_cancel);
}

/* Reports of the members in any order, each compared with the average over
 * all of them */
static void
test_proxy_any_order (void)
{
	const GsAppState states[] = {
		GS_APP_STATE_DOWNLOADING, GS_APP_STATE_INSTALLING, GS_APP_STATE_REMOVING,
		GS_APP_STATE_INSTALLING, GS_APP_STATE_INSTALLING, GS_APP_STATE_INSTALLING,
		GS_APP_STATE_INSTALLED, GS_APP_STATE_INSTALLED, GS_APP_STATE_UNKNOWN,
		GS_APP_STATE_UPDATABLE_LIVE,
	};

	for (guint round = 0; round < 200; round++) {
		Fixture f;
		Model m = { 0 };
		ProxyGroup *group;
		gboolean with_proxy = g_test_rand_bit ();

		m.n_members = g_test_rand_int_range (1, G_N_ELEMENTS (m.members) + 1);
		m.posts = g_string_new (NULL);
		fixture_init (&f, m.n_members - 1);
		group = g_ptr_array_index (f.groups, 0);

		for (guint i = 0; i < 500; i++) {
			/* most updates do not run the proxy itself */
			guint first = (with_proxy || m.n_members == 1) ? 0 : 1;
			guint index = g_test_rand_int_range (first, m.n_members);
			GsAppState state = states[g_test_rand_int_range (0, G_N_ELEMENTS (states))];
			guint progress = g_test_rand_int_range (0, 121);
			gboolean allow_cancel = g_test_rand_int_range (0, 8) != 0;
			ProxyMember member = { group, index };

			if (progress > 110)
				progress = GS_APP_PROGRESS_UNKNOWN;

			if (g_test_rand_int_range (0, 100) == 0) {
				proxy_group_job_ended (group);
				if (m.started)
					model_end (&m);
			} else {
				proxy_member_cb (index == 0 ? f.proxy : g_ptr_array_index (f.apps, index - 1),
						 state, progress, allow_cancel, &member);
				model_report (&m, index, state, progress, allow_cancel);
			}
			assert_posts (m.posts->str);
			g_string_truncate (m.posts, 0);
		}

		g_string_free (m.posts, TRUE);
		fixture_clear (&f);
	}
}

int
main (int argc, char **argv)
{
	g_test_init (&argc, &argv, NULL);

	/* the tests are the main thread */
	g_main_context_acquire (g_main_context_default ());

	g_test_add_func ("/store-runner/proxy/one-by-one", test_proxy_one_by_one);
	g_test_add_func ("/store-runner/proxy/together", test_proxy_together);
	g_test_add_func ("/store-runner/proxy/any-order", test_proxy_any_order);

	return g_test_run ();
}

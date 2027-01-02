/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * Copyright (C) 2024 Red Hat <www.redhat.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "config.h"

#include <adwaita.h>
#include <glib/gi18n.h>

#include "gs-common.h"
#include "gs-dkms-private.h"

#include "gs-dkms-dialog.h"
#include "gs-ui-trace.h"

struct _GsDkmsDialog
{
	AdwDialog parent_instance;

	AdwNavigationView *navigation_view;
	GtkLabel *password_label;
	GtkWidget *i_have_made_a_note_check;
	GtkWidget *next_button;
	GtkWidget *apply_button;

	GCancellable *cancellable;

	gchar *password;  /* (owned): of this dialog's request, shown once */
};

G_DEFINE_TYPE (GsDkmsDialog, gs_dkms_dialog, ADW_TYPE_DIALOG)

static void
gs_dkms_dialog_cancel_button_clicked_cb (GtkWidget *button,
					 GsDkmsDialog *self)
{
	if (self->cancellable != NULL)
		g_cancellable_cancel (self->cancellable);

	adw_dialog_force_close (ADW_DIALOG (self));
}

static void
gs_dkms_dialog_enrolled_cb (GObject *source_object,
			    GAsyncResult *result,
			    gpointer user_data)
{
	g_autoptr(GsDkmsDialog) self = user_data;
	g_autoptr(GError) local_error = NULL;

	if (!gs_dkms_enroll_finish (result, &local_error)) {
		/* the dialog was closed, and its widgets with it */
		if (self->cancellable == NULL || g_cancellable_is_cancelled (self->cancellable))
			return;

		/* the person closed the window asking for their password:
		 * they can try again */
		if (g_error_matches (local_error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
			gtk_widget_set_sensitive (self->apply_button, TRUE);
			return;
		}
		g_debug ("dkms-dialog: Failed to ask for the key: %s", local_error->message);
		gtk_widget_set_sensitive (self->apply_button, TRUE);
		gs_utils_show_error_dialog (GTK_WIDGET (self),
					    /* TRANSLATORS: the heading of an error dialog;
					     * the key is the one a driver is signed with */
					    _("Unable to Enroll the Key"),
					    /* TRANSLATORS: the body of that dialog */
					    _("The firmware was not asked to trust the driver’s key, so the computer was not restarted."),
					    local_error->message);
		return;
	}

	/* the firmware asks at the next start, whenever that is: the page
	 * which opened the dialog shows it once this closes */
	gs_utils_invoke_reboot_async (NULL, NULL, NULL);
	adw_dialog_force_close (ADW_DIALOG (self));
}

static void
gs_dkms_dialog_apply_button_clicked_cb (GtkWidget *button,
					GsDkmsDialog *self)
{
	if (self->cancellable != NULL) {
		g_cancellable_cancel (self->cancellable);
		g_clear_object (&self->cancellable);
	}

	self->cancellable = g_cancellable_new ();

	/* one request at a time: each asks for the administrator's password */
	gtk_widget_set_sensitive (self->apply_button, FALSE);
	gs_dkms_enroll_async (self->password, self->cancellable, gs_dkms_dialog_enrolled_cb, g_object_ref (self));
}

static void
gs_dkms_dialog_next_button_clicked_cb (GtkWidget *button,
				       GsDkmsDialog *self)
{
	adw_navigation_view_push_by_tag (self->navigation_view, "final-page");
}

static void
gs_dkms_dialog_constructed (GObject *object)
{
	GsDkmsDialog *self = GS_DKMS_DIALOG (object);

	G_OBJECT_CLASS (gs_dkms_dialog_parent_class)->constructed (object);

	gtk_label_set_label (self->password_label, self->password);
}

static void
gs_dkms_dialog_dispose (GObject *object)
{
	GsDkmsDialog *self = GS_DKMS_DIALOG (object);

	if (self->cancellable) {
		g_cancellable_cancel (self->cancellable);
		g_clear_object (&self->cancellable);
	}

	G_OBJECT_CLASS (gs_dkms_dialog_parent_class)->dispose (object);
}

static void
gs_dkms_dialog_finalize (GObject *object)
{
	GsDkmsDialog *self = GS_DKMS_DIALOG (object);

	g_clear_pointer (&self->password, g_free);

	G_OBJECT_CLASS (gs_dkms_dialog_parent_class)->finalize (object);
}

static void
gs_dkms_dialog_class_init (GsDkmsDialogClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

	object_class->constructed = gs_dkms_dialog_constructed;
	object_class->dispose = gs_dkms_dialog_dispose;
	object_class->finalize = gs_dkms_dialog_finalize;

	gtk_widget_class_set_template_from_resource (widget_class, "/org/gnome/Software/gs-dkms-dialog.ui");

	gtk_widget_class_bind_template_child (widget_class, GsDkmsDialog, navigation_view);
	gtk_widget_class_bind_template_child (widget_class, GsDkmsDialog, password_label);
	gtk_widget_class_bind_template_child (widget_class, GsDkmsDialog, i_have_made_a_note_check);
	gtk_widget_class_bind_template_child (widget_class, GsDkmsDialog, next_button);
	gtk_widget_class_bind_template_child (widget_class, GsDkmsDialog, apply_button);
	gtk_widget_class_bind_template_callback (widget_class, gs_dkms_dialog_cancel_button_clicked_cb);
	gtk_widget_class_bind_template_callback (widget_class, gs_dkms_dialog_apply_button_clicked_cb);
	gtk_widget_class_bind_template_callback (widget_class, gs_dkms_dialog_next_button_clicked_cb);
}

static void
gs_dkms_dialog_init (GsDkmsDialog *self)
{
	self->password = gs_dkms_dup_new_password ();

	gtk_widget_init_template (GTK_WIDGET (self));

	/* hide leftover notification, if any */
	g_application_withdraw_notification (g_application_get_default (), "dkms-key-pending");
}

/**
 * gs_dkms_dialog_new:
 *
 * A dialog which asks the person to enroll the key of the drivers DKMS
 * builds, which a driver they installed needs with Secure Boot on, and to
 * restart. It gives them the password the firmware asks for then.
 *
 * Returns: (transfer floating): a new #GsDkmsDialog
 */
AdwDialog *
gs_dkms_dialog_new (void)
{
	return g_object_new (GS_TYPE_DKMS_DIALOG, NULL);
}

#ifdef ENABLE_UI_TRACE
/* Adds the page the dialog shows, the password it gives and the buttons a
 * user could press, as the member "dkms_dialog", for the UI trace of the
 * flow tests */
void
gs_dkms_dialog_describe_ui (GsDkmsDialog *self,
                            JsonBuilder  *builder)
{
	AdwNavigationPage *page = adw_navigation_view_get_visible_page (self->navigation_view);
	gboolean on_steps = page != NULL && g_strcmp0 (adw_navigation_page_get_tag (page), "final-page") == 0;

	json_builder_set_member_name (builder, "dkms_dialog");
	json_builder_begin_object (builder);
	json_builder_set_member_name (builder, "page");
	json_builder_add_string_value (builder, on_steps ? "steps" : "password");
	json_builder_set_member_name (builder, "password");
	json_builder_add_string_value (builder, gtk_label_get_label (self->password_label));
	json_builder_set_member_name (builder, "buttons");
	json_builder_begin_array (builder);
	gs_ui_trace_add_button (builder, on_steps ? self->apply_button : self->next_button,
				on_steps ? "enroll" : "next");
	json_builder_end_array (builder);
	json_builder_end_object (builder);
}

/* Presses "noted" (the check that the password was noted down), "next",
 * "enroll" or "cancel" of the dialog, as long as a user could */
gboolean
gs_dkms_dialog_click_ui (GsDkmsDialog *self,
                         const gchar  *button)
{
	AdwNavigationPage *page = adw_navigation_view_get_visible_page (self->navigation_view);
	gboolean on_steps = page != NULL && g_strcmp0 (adw_navigation_page_get_tag (page), "final-page") == 0;

	if (g_strcmp0 (button, "cancel") == 0) {
		gs_dkms_dialog_cancel_button_clicked_cb (NULL, self);
		return TRUE;
	}
	if (g_strcmp0 (button, "noted") == 0 && !on_steps) {
		gtk_check_button_set_active (GTK_CHECK_BUTTON (self->i_have_made_a_note_check), TRUE);
		return TRUE;
	}
	if (g_strcmp0 (button, "next") == 0 && !on_steps)
		return gs_ui_trace_click (self->next_button);
	if (g_strcmp0 (button, "enroll") == 0 && on_steps)
		return gs_ui_trace_click (self->apply_button);

	return FALSE;
}
#endif  /* ENABLE_UI_TRACE */

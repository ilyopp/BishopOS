#include <gtk/gtk.h>
#include <pwd.h>
#include <stdlib.h>
#include <unistd.h>
#include <polkitagent/polkitagent.h>

#define TRIES 3
#define WAIT 30

typedef struct {
	PolkitAgentListener parent;
} Ask;

typedef struct {
	PolkitAgentListenerClass parent;
} AskClass;

typedef struct {
	GTask *task;
	GList *who;
	char *cookie;
	PolkitAgentSession *session;
	GtkWidget *window, *names, *entry, *note, *ok;
	GCancellable *cancel;
	gulong cancelled;
	guint stopping;
	int tries, sent;
} Request;

G_DEFINE_TYPE(Ask, ask, POLKIT_AGENT_TYPE_LISTENER)

static const char css[] =
	"window { border-radius: 12px; }"
	".ask { padding: 22px; }"
	".ask .title { font-size: 120%; font-weight: bold; }"
	".ask entry { min-height: 36px; border-radius: 8px; }"
	".ask entry:focus { border-color: #8a8a8a; box-shadow: none; }"
	".ask button { min-height: 32px; border-radius: 8px; padding: 0 16px; }";

static void begin(Request *r);

static void drop_session(Request *r)
{
	if (!r->session)
		return;
	g_signal_handlers_disconnect_by_data(r->session, r);
	g_clear_object(&r->session);
}

static void end(Request *r, gboolean refused)
{
	if (r->session && refused) {
		g_signal_handlers_disconnect_by_data(r->session, r);
		polkit_agent_session_cancel(r->session);
		g_clear_object(&r->session);
	}
	drop_session(r);
	if (r->cancel) {
		g_signal_handler_disconnect(r->cancel, r->cancelled);
		g_object_unref(r->cancel);
	}
	if (r->stopping)
		g_source_remove(r->stopping);
	gtk_entry_set_text(GTK_ENTRY(r->entry), "");
	gtk_widget_destroy(r->window);
	if (refused)
		g_task_return_new_error(r->task, POLKIT_ERROR, POLKIT_ERROR_CANCELLED, "Cancelled");
	else
		g_task_return_boolean(r->task, TRUE);
	g_object_unref(r->task);
	g_list_free_full(r->who, g_object_unref);
	g_free(r->cookie);
	g_free(r);
}

static gboolean stop(gpointer data)
{
	((Request *)data)->stopping = 0;
	end(data, TRUE);
	return G_SOURCE_REMOVE;
}

static void on_cancelled(GCancellable *c, gpointer data)
{
	Request *r = data;
	(void)c;
	if (!r->stopping)
		r->stopping = g_idle_add(stop, r);
}

static void ready(Request *r, gboolean on)
{
	gtk_widget_set_sensitive(r->entry, on);
	gtk_widget_set_sensitive(r->ok, on);
	if (on)
		gtk_widget_grab_focus(r->entry);
}

static void on_request(PolkitAgentSession *s, const char *text, gboolean echo, gpointer data)
{
	Request *r = data;
	(void)s;
	(void)text;
	gtk_entry_set_visibility(GTK_ENTRY(r->entry), echo);
	r->sent = 0;
	ready(r, TRUE);
}

static void on_text(PolkitAgentSession *s, const char *text, gpointer data)
{
	Request *r = data;
	(void)s;
	gtk_label_set_text(GTK_LABEL(r->note), text);
}

static void on_completed(PolkitAgentSession *s, gboolean gained, gpointer data)
{
	Request *r = data;
	(void)s;
	if (gained) {
		end(r, FALSE);
		return;
	}
	drop_session(r);
	if (r->sent && ++r->tries >= TRIES) {
		end(r, TRUE);
		return;
	}
	if (!r->sent) {
		gtk_label_set_text(GTK_LABEL(r->note), "This account cannot be checked");
		ready(r, FALSE);
		return;
	}
	gtk_label_set_text(GTK_LABEL(r->note), "Wrong password");
	begin(r);
}

static void begin(Request *r)
{
	int i = gtk_combo_box_get_active(GTK_COMBO_BOX(r->names));
	drop_session(r);
	r->sent = 0;
	gtk_entry_set_text(GTK_ENTRY(r->entry), "");
	ready(r, FALSE);
	r->session = polkit_agent_session_new(g_list_nth_data(r->who, MAX(i, 0)), r->cookie);
	g_signal_connect(r->session, "request", G_CALLBACK(on_request), r);
	g_signal_connect(r->session, "show-info", G_CALLBACK(on_text), r);
	g_signal_connect(r->session, "show-error", G_CALLBACK(on_text), r);
	g_signal_connect(r->session, "completed", G_CALLBACK(on_completed), r);
	polkit_agent_session_initiate(r->session);
}

static void on_name(GtkComboBox *box, gpointer data)
{
	Request *r = data;
	(void)box;
	if (r->session) {
		g_signal_handlers_disconnect_by_data(r->session, r);
		polkit_agent_session_cancel(r->session);
		g_clear_object(&r->session);
	}
	gtk_label_set_text(GTK_LABEL(r->note), "");
	begin(r);
}

static void on_ok(GtkWidget *w, gpointer data)
{
	Request *r = data;
	(void)w;
	if (!r->session || r->sent)
		return;
	r->sent = 1;
	gtk_label_set_text(GTK_LABEL(r->note), "");
	ready(r, FALSE);
	polkit_agent_session_response(r->session, gtk_entry_get_text(GTK_ENTRY(r->entry)));
}

static void on_refuse(GtkWidget *w, gpointer data)
{
	(void)w;
	end(data, TRUE);
}

static gboolean on_close(GtkWidget *w, GdkEvent *e, gpointer data)
{
	(void)w;
	(void)e;
	end(data, TRUE);
	return TRUE;
}

static gboolean on_key(GtkWidget *w, GdkEventKey *e, gpointer data)
{
	(void)w;
	if (e->keyval != GDK_KEY_Escape)
		return FALSE;
	end(data, TRUE);
	return TRUE;
}

static GtkWidget *label(const char *text, const char *class)
{
	GtkWidget *w = gtk_label_new(text);
	gtk_label_set_xalign(GTK_LABEL(w), 0);
	gtk_label_set_line_wrap(GTK_LABEL(w), TRUE);
	gtk_label_set_max_width_chars(GTK_LABEL(w), 46);
	if (class)
		gtk_style_context_add_class(gtk_widget_get_style_context(w), class);
	return w;
}

static void show(Request *r, const char *message, const char *action)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12), *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget *no = gtk_button_new_with_label("Cancel");
	GList *l;
	int i = 0, mine = 0;
	r->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	r->names = gtk_combo_box_text_new();
	r->entry = gtk_entry_new();
	r->note = label("", NULL);
	r->ok = gtk_button_new_with_label("Allow");
	for (l = r->who; l; l = l->next, i++) {
		struct passwd *pw = getpwuid(polkit_unix_user_get_uid(l->data));
		char *id = pw ? g_strdup(pw->pw_name) : g_strdup_printf("%d", polkit_unix_user_get_uid(l->data));
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(r->names), id);
		g_free(id);
		if (polkit_unix_user_get_uid(l->data) == (int)getuid())
			mine = i;
	}
	gtk_combo_box_set_active(GTK_COMBO_BOX(r->names), mine);
	gtk_widget_set_tooltip_text(r->window, action);
	gtk_window_set_title(GTK_WINDOW(r->window), "Password needed");
	gtk_window_set_resizable(GTK_WINDOW(r->window), FALSE);
	gtk_window_set_position(GTK_WINDOW(r->window), GTK_WIN_POS_CENTER);
	gtk_window_set_type_hint(GTK_WINDOW(r->window), GDK_WINDOW_TYPE_HINT_DIALOG);
	gtk_window_set_keep_above(GTK_WINDOW(r->window), TRUE);
	gtk_style_context_add_class(gtk_widget_get_style_context(box), "ask");
	gtk_entry_set_visibility(GTK_ENTRY(r->entry), FALSE);
	gtk_entry_set_input_purpose(GTK_ENTRY(r->entry), GTK_INPUT_PURPOSE_PASSWORD);
	gtk_entry_set_placeholder_text(GTK_ENTRY(r->entry), "Password");
	gtk_box_pack_start(GTK_BOX(box), label("Password needed", "title"), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), label(message, NULL), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), r->names, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), r->entry, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), r->note, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(row), r->ok, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(row), no, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(r->window), box);
	g_signal_connect(r->names, "changed", G_CALLBACK(on_name), r);
	g_signal_connect(r->entry, "activate", G_CALLBACK(on_ok), r);
	g_signal_connect(r->ok, "clicked", G_CALLBACK(on_ok), r);
	g_signal_connect(no, "clicked", G_CALLBACK(on_refuse), r);
	g_signal_connect(r->window, "delete-event", G_CALLBACK(on_close), r);
	g_signal_connect(r->window, "key-press-event", G_CALLBACK(on_key), r);
	gtk_widget_show_all(box);
	gtk_widget_set_visible(r->names, i > 1);
	gtk_window_present(GTK_WINDOW(r->window));
}

static void initiate(PolkitAgentListener *listener, const char *action, const char *message, const char *icon, PolkitDetails *details,
		     const char *cookie, GList *identities, GCancellable *cancel, GAsyncReadyCallback done, gpointer data)
{
	GTask *task = g_task_new(listener, NULL, done, data);
	Request *r;
	GList *l, *who = NULL;
	(void)icon;
	(void)details;
	for (l = identities; l; l = l->next)
		if (POLKIT_IS_UNIX_USER(l->data))
			who = g_list_append(who, g_object_ref(l->data));
	if (!who) {
		g_task_return_new_error(task, POLKIT_ERROR, POLKIT_ERROR_FAILED, "Nobody may allow this");
		g_object_unref(task);
		return;
	}
	r = g_new0(Request, 1);
	r->task = task;
	r->who = who;
	r->cookie = g_strdup(cookie);
	show(r, message, action);
	if (cancel) {
		r->cancel = g_object_ref(cancel);
		r->cancelled = g_signal_connect(cancel, "cancelled", G_CALLBACK(on_cancelled), r);
	}
	begin(r);
}

static gboolean finish(PolkitAgentListener *listener, GAsyncResult *result, GError **error)
{
	(void)listener;
	return g_task_propagate_boolean(G_TASK(result), error);
}

static void ask_class_init(AskClass *class)
{
	POLKIT_AGENT_LISTENER_CLASS(class)->initiate_authentication = initiate;
	POLKIT_AGENT_LISTENER_CLASS(class)->initiate_authentication_finish = finish;
}

static void ask_init(Ask *ask)
{
	(void)ask;
}

static gboolean enroll(gpointer data)
{
	static int tries;
	GError *error = NULL;
	PolkitSubject *session = polkit_unix_session_new_for_process_sync(getpid(), NULL, &error);
	gpointer held = session ? polkit_agent_listener_register(data, POLKIT_AGENT_REGISTER_FLAGS_NONE, session, NULL, NULL, &error) : NULL;
	g_clear_object(&session);
	if (held)
		return G_SOURCE_REMOVE;
	if (++tries < WAIT) {
		g_clear_error(&error);
		return G_SOURCE_CONTINUE;
	}
	g_printerr("polkit-ask: %s\n", error ? error->message : "no session");
	exit(1);
}

int main(int argc, char **argv)
{
	GtkCssProvider *style;
	Ask *ask;
	if (!gtk_init_check(&argc, &argv)) {
		g_printerr("polkit-ask: no screen\n");
		return 1;
	}
	style = gtk_css_provider_new();
	gtk_css_provider_load_from_data(style, css, -1, NULL);
	gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(style), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	ask = g_object_new(ask_get_type(), NULL);
	if (enroll(ask) == G_SOURCE_CONTINUE)
		g_timeout_add_seconds(1, enroll, ask);
	gtk_main();
	return 0;
}

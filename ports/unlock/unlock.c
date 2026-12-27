#include <gio/gio.h>
#include <pwd.h>
#include <security/pam_appl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define VERIFIER "org.gnome.DisplayManager.UserVerifier"
#define PASSWORD "gdm-password"
#define QUIET 60

static const char manager_xml[] =
	"<node><interface name='org.gnome.DisplayManager.Manager'>"
	"<method name='RegisterDisplay'><arg direction='in' type='a{ss}'/></method>"
	"<method name='RegisterSession'><arg direction='in' type='a{sv}'/></method>"
	"<method name='OpenSession'><arg direction='out' type='s'/></method>"
	"<method name='OpenReauthenticationChannel'><arg direction='in' type='s'/><arg direction='out' type='s'/></method>"
	"<property name='Version' type='s' access='read'/>"
	"</interface></node>";
static const char verifier_xml[] =
	"<node><interface name='" VERIFIER "'>"
	"<method name='EnableExtensions'><arg direction='in' type='as'/></method>"
	"<method name='BeginVerification'><arg direction='in' type='s'/></method>"
	"<method name='BeginVerificationForUser'><arg direction='in' type='s'/><arg direction='in' type='s'/></method>"
	"<method name='AnswerQuery'><arg direction='in' type='s'/><arg direction='in' type='s'/></method>"
	"<method name='Cancel'/>"
	"<signal name='ConversationStarted'><arg type='s'/></signal>"
	"<signal name='ConversationStopped'><arg type='s'/></signal>"
	"<signal name='SecretInfoQuery'><arg type='s'/><arg type='s'/></signal>"
	"<signal name='VerificationFailed'><arg type='s'/></signal>"
	"<signal name='VerificationComplete'><arg type='s'/></signal>"
	"</interface></node>";

struct channel {
	GDBusServer *server;
	GDBusConnection *link;
	char *user;
	guint timer, object;
	unsigned round;
	guint32 uid;
	gboolean asked, busy;
};

struct attempt {
	char *user, *word;
	unsigned round;
};

static GMainLoop *loop;
static GDBusNodeInfo *manager, *verifier;
static GDBusConnection *system_bus;
static guint quiet;
static int channels;

static gboolean leave(gpointer data)
{
	(void)data;
	quiet = 0;
	g_main_loop_quit(loop);
	return G_SOURCE_REMOVE;
}

static void touch(void)
{
	if (quiet)
		g_source_remove(quiet);
	quiet = channels ? 0 : g_timeout_add_seconds(QUIET, leave, NULL);
}

static void channel_free(gpointer data)
{
	struct channel *c = data;
	if (c->timer)
		g_source_remove(c->timer);
	g_dbus_server_stop(c->server);
	g_object_unref(c->server);
	if (c->link)
		g_dbus_connection_unregister_object(c->link, c->object);
	g_clear_object(&c->link);
	g_free(c->user);
	g_free(c);
	channels--;
	touch();
}

static void attempt_free(gpointer data)
{
	struct attempt *a = data;
	explicit_bzero(a->word, strlen(a->word));
	g_free(a->word);
	g_free(a->user);
	g_free(a);
}

static int answer(int n, const struct pam_message **msg, struct pam_response **out, void *data)
{
	struct pam_response *r = calloc(n, sizeof *r);
	if (!r)
		return PAM_BUF_ERR;
	for (int i = 0; i < n; i++)
		if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF && !(r[i].resp = strdup(data))) {
			while (i--)
				free(r[i].resp);
			free(r);
			return PAM_BUF_ERR;
		}
	*out = r;
	return PAM_SUCCESS;
}

static gboolean good(const char *user, const char *word)
{
	struct pam_conv conv = { answer, (void *)word };
	pam_handle_t *h;
	int code = pam_start(PASSWORD, user, &conv, &h);
	if (code)
		return FALSE;
	code = pam_authenticate(h, 0);
	pam_end(h, code);
	return code == PAM_SUCCESS;
}

static void check(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
	struct attempt *a = data;
	(void)source, (void)cancel;
	g_task_return_boolean(task, good(a->user, a->word));
}

static void say(struct channel *c, const char *signal, GVariant *args)
{
	g_dbus_connection_emit_signal(c->link, NULL, "/org/gnome/DisplayManager/Session", VERIFIER, signal, args, NULL);
}

static GVariant *login(const char *path, const char *interface, const char *method, GVariant *args, const char *type)
{
	GError *error = NULL;
	GVariant *reply = g_dbus_connection_call_sync(system_bus, "org.freedesktop.login1", path, interface, method, args,
		G_VARIANT_TYPE(type), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, &error);
	if (!reply) {
		g_printerr("unlock: %s: %s\n", method, error->message);
		g_error_free(error);
	}
	return reply;
}

static void open_screen(guint32 uid)
{
	GVariant *user, *shown, *pair, *done;
	const char *path;
	user = login("/org/freedesktop/login1", "org.freedesktop.login1.Manager", "GetUser", g_variant_new("(u)", uid), "(o)");
	if (!user)
		return;
	g_variant_get(user, "(&o)", &path);
	shown = login(path, "org.freedesktop.DBus.Properties", "Get", g_variant_new("(ss)", "org.freedesktop.login1.User", "Display"), "(v)");
	g_variant_unref(user);
	if (!shown)
		return;
	g_variant_get(shown, "(v)", &pair);
	g_variant_get(pair, "(&s&o)", NULL, &path);
	done = login(path, "org.freedesktop.login1.Session", "Unlock", NULL, "()");
	if (done)
		g_variant_unref(done);
	g_variant_unref(pair);
	g_variant_unref(shown);
}

static void checked(GObject *link, GAsyncResult *result, gpointer data)
{
	struct attempt *a = g_task_get_task_data(G_TASK(result));
	struct channel *c = g_object_get_data(link, "channel");
	gboolean ok = g_task_propagate_boolean(G_TASK(result), NULL);
	(void)data;
	if (!c)
		return;
	c->busy = FALSE;
	if (c->round != a->round)
		return;
	say(c, ok ? "VerificationComplete" : "VerificationFailed", g_variant_new("(s)", PASSWORD));
	if (ok)
		open_screen(c->uid);
	else
		say(c, "ConversationStopped", g_variant_new("(s)", PASSWORD));
}

static void session_call(GDBusConnection *link, const char *sender, const char *path, const char *interface, const char *method,
			 GVariant *args, GDBusMethodInvocation *call, gpointer data)
{
	struct channel *c = data;
	const char *service = "", *text = "";
	(void)sender, (void)path, (void)interface;
	if (!strcmp(method, "BeginVerificationForUser") || !strcmp(method, "AnswerQuery"))
		g_variant_get(args, "(&s&s)", &service, &text);
	if (!strcmp(method, "BeginVerificationForUser")) {
		if (strcmp(service, PASSWORD) || strcmp(text, c->user)) {
			g_dbus_method_invocation_return_dbus_error(call,
				"org.gnome.DisplayManager.SessionWorker.Error.ServiceUnavailable", "Only the password is checked");
			return;
		}
		c->round++;
		c->asked = TRUE;
		g_dbus_method_invocation_return_value(call, NULL);
		say(c, "ConversationStarted", g_variant_new("(s)", PASSWORD));
		say(c, "SecretInfoQuery", g_variant_new("(ss)", PASSWORD, "Password:"));
		return;
	}
	if (!strcmp(method, "AnswerQuery")) {
		struct attempt *a;
		GTask *task;
		if (strcmp(service, PASSWORD) || !c->asked || c->busy) {
			g_dbus_method_invocation_return_dbus_error(call, "org.freedesktop.DBus.Error.AccessDenied", "Nothing was asked");
			return;
		}
		c->asked = FALSE;
		c->busy = TRUE;
		g_dbus_method_invocation_return_value(call, NULL);
		a = g_new0(struct attempt, 1);
		a->user = g_strdup(c->user);
		a->word = g_strdup(text);
		a->round = c->round;
		task = g_task_new(link, NULL, checked, NULL);
		g_task_set_task_data(task, a, attempt_free);
		g_task_run_in_thread(task, check);
		g_object_unref(task);
		return;
	}
	if (!strcmp(method, "Cancel")) {
		c->round++;
		c->asked = FALSE;
	} else if (strcmp(method, "EnableExtensions")) {
		g_dbus_method_invocation_return_dbus_error(call, "org.freedesktop.DBus.Error.AccessDenied", "Name the user");
		return;
	}
	g_dbus_method_invocation_return_value(call, NULL);
}

static void closed(GDBusConnection *link, gboolean asked, GError *error, gpointer data)
{
	(void)asked, (void)error, (void)data;
	g_object_set_data(G_OBJECT(link), "channel", NULL);
}

static gboolean opened(GDBusServer *server, GDBusConnection *link, gpointer data)
{
	static const GDBusInterfaceVTable table = { session_call, NULL, NULL, { NULL } };
	struct channel *c = data;
	(void)server;
	if (c->link)
		return FALSE;
	c->object = g_dbus_connection_register_object(link, "/org/gnome/DisplayManager/Session", verifier->interfaces[0], &table, c, NULL, NULL);
	if (!c->object)
		return FALSE;
	g_source_remove(c->timer);
	c->timer = 0;
	c->link = g_object_ref(link);
	g_object_set_data_full(G_OBJECT(link), "channel", c, channel_free);
	g_signal_connect(link, "closed", G_CALLBACK(closed), NULL);
	return TRUE;
}

static gboolean allowed(GDBusAuthObserver *observer, GIOStream *stream, GCredentials *who, gpointer data)
{
	(void)observer, (void)stream;
	return who && g_credentials_get_unix_user(who, NULL) == GPOINTER_TO_UINT(data);
}

static gboolean mechanism(GDBusAuthObserver *observer, const char *name, gpointer data)
{
	(void)observer, (void)data;
	return !strcmp(name, "EXTERNAL");
}

static gboolean forget(gpointer data)
{
	struct channel *c = data;
	c->timer = 0;
	channel_free(c);
	return G_SOURCE_REMOVE;
}

static void manager_call(GDBusConnection *bus, const char *sender, const char *path, const char *interface, const char *method,
			 GVariant *args, GDBusMethodInvocation *call, gpointer data)
{
	GError *error = NULL;
	GDBusAuthObserver *observer;
	GVariant *reply;
	struct passwd *pw;
	struct channel *c;
	const char *user, *address;
	char *guid;
	guint32 uid;
	(void)path, (void)interface, (void)data;
	touch();
	if (!strcmp(method, "RegisterDisplay") || !strcmp(method, "RegisterSession")) {
		g_dbus_method_invocation_return_value(call, NULL);
		return;
	}
	if (strcmp(method, "OpenReauthenticationChannel")) {
		g_dbus_method_invocation_return_dbus_error(call, "org.freedesktop.DBus.Error.AccessDenied", "Bishop logs in, not this service");
		return;
	}
	g_variant_get(args, "(&s)", &user);
	reply = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
		"GetConnectionUnixUser", g_variant_new("(s)", sender), G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, &error);
	if (!reply) {
		g_dbus_method_invocation_take_error(call, error);
		return;
	}
	g_variant_get(reply, "(u)", &uid);
	g_variant_unref(reply);
	pw = getpwnam(user);
	if (!pw || pw->pw_uid != uid) {
		g_dbus_method_invocation_return_dbus_error(call, "org.freedesktop.DBus.Error.AccessDenied", "Not your session");
		return;
	}
	observer = g_dbus_auth_observer_new();
	g_signal_connect(observer, "authorize-authenticated-peer", G_CALLBACK(allowed), GUINT_TO_POINTER(uid));
	g_signal_connect(observer, "allow-mechanism", G_CALLBACK(mechanism), NULL);
	guid = g_dbus_generate_guid();
	c = g_new0(struct channel, 1);
	c->server = g_dbus_server_new_sync("unix:dir=/run/unlock", G_DBUS_SERVER_FLAGS_NONE, guid, observer, NULL, &error);
	g_free(guid);
	g_object_unref(observer);
	if (!c->server) {
		g_free(c);
		g_dbus_method_invocation_take_error(call, error);
		return;
	}
	address = g_dbus_server_get_client_address(c->server);
	if (!g_str_has_prefix(address, "unix:path=") || lchown(address + strlen("unix:path="), uid, pw->pw_gid)) {
		g_object_unref(c->server);
		g_free(c);
		g_dbus_method_invocation_return_dbus_error(call, "org.freedesktop.DBus.Error.Failed", "Cannot give the channel to its user");
		return;
	}
	channels++;
	touch();
	c->uid = uid;
	c->user = g_strdup(user);
	c->timer = g_timeout_add_seconds(30, forget, c);
	g_signal_connect(c->server, "new-connection", G_CALLBACK(opened), c);
	g_dbus_server_start(c->server);
	g_dbus_method_invocation_return_value(call, g_variant_new("(s)", address));
}

static GVariant *manager_get(GDBusConnection *bus, const char *sender, const char *path, const char *interface, const char *name,
			     GError **error, gpointer data)
{
	(void)bus, (void)sender, (void)path, (void)interface, (void)name, (void)error, (void)data;
	return g_variant_new_string("51.0");
}

static void ready(GDBusConnection *bus, const char *name, gpointer data)
{
	static const GDBusInterfaceVTable table = { manager_call, manager_get, NULL, { NULL } };
	(void)name, (void)data;
	system_bus = bus;
	g_dbus_connection_register_object(bus, "/org/gnome/DisplayManager/Manager", manager->interfaces[0], &table, NULL, NULL, NULL);
}

static void lost(GDBusConnection *bus, const char *name, gpointer data)
{
	(void)bus, (void)name, (void)data;
	g_main_loop_quit(loop);
}

int main(void)
{
	manager = g_dbus_node_info_new_for_xml(manager_xml, NULL);
	verifier = g_dbus_node_info_new_for_xml(verifier_xml, NULL);
	if (g_mkdir_with_parents("/run/unlock", 0755))
		return 1;
	loop = g_main_loop_new(NULL, FALSE);
	g_bus_own_name(G_BUS_TYPE_SYSTEM, "org.gnome.DisplayManager", G_BUS_NAME_OWNER_FLAGS_NONE, ready, NULL, lost, NULL, NULL);
	touch();
	g_main_loop_run(loop);
	return 0;
}

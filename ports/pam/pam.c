#define _GNU_SOURCE
#include "pam_appl.h"
#include <errno.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define ITEMS 14
#define ENVS 64

struct pam_handle {
	struct pam_conv conv;
	char *item[ITEMS];
	char *env[ENVS + 1];
	void (*delay)(int, unsigned, void *);
	unsigned usec;
};

static void drop(char *s)
{
	if (s)
		explicit_bzero(s, strlen(s));
	free(s);
}

int pam_start(const char *service, const char *user, const struct pam_conv *conv, pam_handle_t **out)
{
	pam_handle_t *h = calloc(1, sizeof *h);
	*out = h;
	if (!h)
		return PAM_BUF_ERR;
	h->conv = *conv;
	if (pam_set_item(h, PAM_SERVICE, service) || (user && pam_set_item(h, PAM_USER, user))) {
		pam_end(h, PAM_BUF_ERR);
		*out = NULL;
		return PAM_BUF_ERR;
	}
	return PAM_SUCCESS;
}

int pam_start_confdir(const char *service, const char *user, const struct pam_conv *conv, const char *dir, pam_handle_t **out)
{
	(void)dir;
	return pam_start(service, user, conv, out);
}

int pam_end(pam_handle_t *h, int status)
{
	(void)status;
	if (!h)
		return PAM_SYSTEM_ERR;
	for (int i = 0; i < ITEMS; i++)
		drop(h->item[i]);
	for (int i = 0; h->env[i]; i++)
		free(h->env[i]);
	free(h);
	return PAM_SUCCESS;
}

static int ask(pam_handle_t *h, int style, const char *text, char **answer)
{
	struct pam_message m = { style, text };
	const struct pam_message *list = &m;
	struct pam_response *r = NULL;
	int code;
	if (!h->conv.conv)
		return PAM_CONV_ERR;
	code = h->conv.conv(1, &list, &r, h->conv.appdata_ptr);
	*answer = r ? r->resp : NULL;
	free(r);
	if (code || !*answer) {
		drop(*answer);
		*answer = NULL;
		return PAM_CONV_ERR;
	}
	return PAM_SUCCESS;
}

static int check(const char *user, const char *word)
{
	extern char **environ;
	char *args[] = { "check", (char *)user, NULL };
	posix_spawn_file_actions_t acts;
	posix_spawnattr_t attr;
	sigset_t set;
	size_t len = strlen(word) + 1, done = 0;
	int fd[2], status = -1, bad;
	pid_t pid, got;
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd))
		return PAM_SYSTEM_ERR;
	posix_spawn_file_actions_init(&acts);
	posix_spawnattr_init(&attr);
	posix_spawn_file_actions_adddup2(&acts, fd[0], 0);
	sigemptyset(&set);
	posix_spawnattr_setsigmask(&attr, &set);
	sigfillset(&set);
	posix_spawnattr_setsigdefault(&attr, &set);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
	bad = posix_spawn(&pid, HELPER, &acts, &attr, args, environ);
	posix_spawn_file_actions_destroy(&acts);
	posix_spawnattr_destroy(&attr);
	close(fd[0]);
	while (!bad && done < len) {
		ssize_t n = send(fd[1], word + done, len - done, MSG_NOSIGNAL);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		done += n;
	}
	close(fd[1]);
	if (bad)
		return PAM_AUTHINFO_UNAVAIL;
	while ((got = waitpid(pid, &status, 0)) < 0 && errno == EINTR)
		;
	if (got != pid || !WIFEXITED(status))
		return PAM_SYSTEM_ERR;
	return WEXITSTATUS(status) == 0 && done == len ? PAM_SUCCESS : WEXITSTATUS(status) == 2 ? PAM_AUTHINFO_UNAVAIL : PAM_AUTH_ERR;
}

static int asks_password(const char *service)
{
	static const char *const other[] = { "fingerprint", "smartcard", "face", "u2f", "passkey", "switchable", "autologin", NULL };
	if (!service)
		return 0;
	for (int i = 0; other[i]; i++)
		if (strstr(service, other[i]))
			return 0;
	return 1;
}

int pam_authenticate(pam_handle_t *h, int flags)
{
	char *word;
	int code;
	(void)flags;
	if (!asks_password(h->item[PAM_SERVICE]))
		return PAM_AUTHINFO_UNAVAIL;
	if (!h->item[PAM_USER] || !*h->item[PAM_USER]) {
		code = ask(h, PAM_PROMPT_ECHO_ON, h->item[PAM_USER_PROMPT] ? h->item[PAM_USER_PROMPT] : "login: ", &word);
		if (code)
			return code;
		code = pam_set_item(h, PAM_USER, word);
		drop(word);
		if (code)
			return code;
	}
	code = ask(h, PAM_PROMPT_ECHO_OFF, "Password: ", &word);
	if (code)
		return code;
	code = check(h->item[PAM_USER], word);
	if (!code) {
		drop(h->item[PAM_AUTHTOK]);
		h->item[PAM_AUTHTOK] = word;
	} else {
		drop(word);
	}
	if (h->delay)
		h->delay(code, code ? h->usec : 0, h->conv.appdata_ptr);
	h->usec = 0;
	return code;
}

int pam_acct_mgmt(pam_handle_t *h, int flags)
{
	(void)flags;
	return h->item[PAM_USER] && getpwnam(h->item[PAM_USER]) ? PAM_SUCCESS : PAM_USER_UNKNOWN;
}

int pam_setcred(pam_handle_t *h, int flags)
{
	(void)h, (void)flags;
	return PAM_SUCCESS;
}

int pam_open_session(pam_handle_t *h, int flags)
{
	(void)h, (void)flags;
	return PAM_SUCCESS;
}

int pam_close_session(pam_handle_t *h, int flags)
{
	(void)h, (void)flags;
	return PAM_SUCCESS;
}

int pam_chauthtok(pam_handle_t *h, int flags)
{
	(void)h, (void)flags;
	return PAM_AUTHTOK_ERR;
}

int pam_set_item(pam_handle_t *h, int item, const void *value)
{
	char *copy = NULL;
	if (item == PAM_CONV) {
		if (!value)
			return PAM_PERM_DENIED;
		h->conv = *(const struct pam_conv *)value;
		return PAM_SUCCESS;
	}
	if (item == PAM_FAIL_DELAY) {
		h->delay = (void (*)(int, unsigned, void *))value;
		return PAM_SUCCESS;
	}
	if (item == PAM_XAUTHDATA)
		return PAM_SUCCESS;
	if (item < 1 || item >= ITEMS || item == PAM_AUTHTOK || item == PAM_OLDAUTHTOK)
		return PAM_BAD_ITEM;
	if (value && !(copy = strdup(value)))
		return PAM_BUF_ERR;
	drop(h->item[item]);
	h->item[item] = copy;
	return PAM_SUCCESS;
}

int pam_get_item(const pam_handle_t *h, int item, const void **value)
{
	*value = NULL;
	if (item < 1 || item >= ITEMS || item == PAM_AUTHTOK || item == PAM_OLDAUTHTOK)
		return PAM_BAD_ITEM;
	*value = item == PAM_CONV ? (const void *)&h->conv : item == PAM_FAIL_DELAY ? (const void *)h->delay : h->item[item];
	return PAM_SUCCESS;
}

int pam_putenv(pam_handle_t *h, const char *pair)
{
	size_t name = strcspn(pair, "=");
	int i = 0, last;
	char *copy;
	if (!name)
		return PAM_BAD_ITEM;
	while (h->env[i] && (strncmp(h->env[i], pair, name) || h->env[i][name] != '='))
		i++;
	if (!pair[name]) {
		if (!h->env[i])
			return PAM_BAD_ITEM;
		free(h->env[i]);
		for (last = i; h->env[last + 1]; last++)
			;
		h->env[i] = last == i ? NULL : h->env[last];
		h->env[last] = NULL;
		return PAM_SUCCESS;
	}
	if (i == ENVS || !(copy = strdup(pair)))
		return PAM_BUF_ERR;
	free(h->env[i]);
	h->env[i] = copy;
	return PAM_SUCCESS;
}

const char *pam_getenv(pam_handle_t *h, const char *name)
{
	size_t len = strlen(name);
	for (int i = 0; h->env[i]; i++)
		if (!strncmp(h->env[i], name, len) && h->env[i][len] == '=')
			return h->env[i] + len + 1;
	return NULL;
}

char **pam_getenvlist(pam_handle_t *h)
{
	char **list = calloc(ENVS + 1, sizeof *list);
	for (int i = 0; list && h->env[i]; i++)
		if (!(list[i] = strdup(h->env[i])))
			break;
	return list;
}

const char *pam_strerror(pam_handle_t *h, int code)
{
	(void)h;
	switch (code) {
	case PAM_SUCCESS: return "Success";
	case PAM_AUTH_ERR: return "Wrong password";
	case PAM_AUTHINFO_UNAVAIL: return "This way to log in is not available";
	case PAM_USER_UNKNOWN: return "No such user";
	case PAM_CONV_ERR: return "No answer";
	case PAM_AUTHTOK_ERR: return "Change the password with passwd";
	case PAM_BUF_ERR: return "Out of memory";
	default: return "The password could not be checked";
	}
}

int pam_fail_delay(pam_handle_t *h, unsigned int usec)
{
	if (usec > h->usec)
		h->usec = usec;
	return PAM_SUCCESS;
}

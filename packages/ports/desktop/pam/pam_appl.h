#ifndef SECURITY_PAM_APPL_H
#define SECURITY_PAM_APPL_H
#ifdef __cplusplus
extern "C" {
#endif
enum {
	PAM_SUCCESS, PAM_OPEN_ERR, PAM_SYMBOL_ERR, PAM_SERVICE_ERR, PAM_SYSTEM_ERR, PAM_BUF_ERR, PAM_PERM_DENIED, PAM_AUTH_ERR,
	PAM_CRED_INSUFFICIENT, PAM_AUTHINFO_UNAVAIL, PAM_USER_UNKNOWN, PAM_MAXTRIES, PAM_NEW_AUTHTOK_REQD, PAM_ACCT_EXPIRED,
	PAM_SESSION_ERR, PAM_CRED_UNAVAIL, PAM_CRED_EXPIRED, PAM_CRED_ERR, PAM_NO_MODULE_DATA, PAM_CONV_ERR, PAM_AUTHTOK_ERR,
	PAM_AUTHTOK_RECOVERY_ERR, PAM_AUTHTOK_LOCK_BUSY, PAM_AUTHTOK_DISABLE_AGING, PAM_TRY_AGAIN, PAM_IGNORE, PAM_ABORT,
	PAM_AUTHTOK_EXPIRED, PAM_MODULE_UNKNOWN, PAM_BAD_ITEM, PAM_CONV_AGAIN, PAM_INCOMPLETE
};
#define PAM_SERVICE 1
#define PAM_USER 2
#define PAM_TTY 3
#define PAM_RHOST 4
#define PAM_CONV 5
#define PAM_AUTHTOK 6
#define PAM_OLDAUTHTOK 7
#define PAM_RUSER 8
#define PAM_USER_PROMPT 9
#define PAM_FAIL_DELAY 10
#define PAM_XDISPLAY 11
#define PAM_XAUTHDATA 12
#define PAM_AUTHTOK_TYPE 13
#define PAM_SILENT 0x8000
#define PAM_DISALLOW_NULL_AUTHTOK 1
#define PAM_ESTABLISH_CRED 2
#define PAM_DELETE_CRED 4
#define PAM_REINITIALIZE_CRED 8
#define PAM_REFRESH_CRED 16
#define PAM_CHANGE_EXPIRED_AUTHTOK 32
#define PAM_PROMPT_ECHO_OFF 1
#define PAM_PROMPT_ECHO_ON 2
#define PAM_ERROR_MSG 3
#define PAM_TEXT_INFO 4
#define PAM_MAX_NUM_MSG 32
#define PAM_MAX_MSG_SIZE 512
#define PAM_MAX_RESP_SIZE 512
#define PAM_DATA_SILENT 0x40000000
#define PAM_FAIL_DELAY_SUPPORTED 1
#define PAM_EXTERN extern
typedef struct pam_handle pam_handle_t;
struct pam_message {
	int msg_style;
	const char *msg;
};
struct pam_response {
	char *resp;
	int resp_retcode;
};
struct pam_conv {
	int (*conv)(int, const struct pam_message **, struct pam_response **, void *);
	void *appdata_ptr;
};
struct pam_xauth_data {
	int namelen;
	char *name;
	int datalen;
	char *data;
};
int pam_start(const char *service, const char *user, const struct pam_conv *conv, pam_handle_t **out);
int pam_start_confdir(const char *service, const char *user, const struct pam_conv *conv, const char *dir, pam_handle_t **out);
int pam_end(pam_handle_t *h, int status);
int pam_authenticate(pam_handle_t *h, int flags);
int pam_acct_mgmt(pam_handle_t *h, int flags);
int pam_setcred(pam_handle_t *h, int flags);
int pam_open_session(pam_handle_t *h, int flags);
int pam_close_session(pam_handle_t *h, int flags);
int pam_chauthtok(pam_handle_t *h, int flags);
int pam_set_item(pam_handle_t *h, int item, const void *value);
int pam_get_item(const pam_handle_t *h, int item, const void **value);
int pam_putenv(pam_handle_t *h, const char *pair);
const char *pam_getenv(pam_handle_t *h, const char *name);
char **pam_getenvlist(pam_handle_t *h);
const char *pam_strerror(pam_handle_t *h, int code);
int pam_fail_delay(pam_handle_t *h, unsigned int usec);
#ifdef __cplusplus
}
#endif
#endif

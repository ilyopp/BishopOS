#include "gdm-user-switching.h"

gboolean gdm_goto_login_session_sync(GCancellable *cancellable, GError **error)
{
	(void)cancellable;
	g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Log out to change user");
	return FALSE;
}

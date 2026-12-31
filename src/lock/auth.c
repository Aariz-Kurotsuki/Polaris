#include "auth.h"

#include <security/pam_appl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void lock_wipe(void *p, size_t n) {
	if (!p || n == 0)
		return;
	volatile unsigned char *v = (volatile unsigned char *)p;
	while (n--)
		*v++ = 0;
}

static bool pam_service_file_ok(const char *confdir, const char *name) {
	if (!name || !*name || strchr(name, '/'))
		return false;
	char buf[600];
	int n = snprintf(buf, sizeof(buf), "%s/%s",
		(confdir && confdir[0]) ? confdir : "/etc/pam.d", name);
	if (n <= 0 || (size_t)n >= sizeof(buf))
		return false;
	struct stat st;
	return stat(buf, &st) == 0 && S_ISREG(st.st_mode) && access(buf, R_OK) == 0;
}

const char *lock_pam_service_resolve(const char *confdir, const char *explicit_name,
		char *out, size_t cap) {
	if (!out || cap == 0)
		return "";
	if (explicit_name && explicit_name[0])
		snprintf(out, cap, "%s", explicit_name);
	else if (pam_service_file_ok(confdir, "polaris-lock"))
		snprintf(out, cap, "polaris-lock");
	else
		snprintf(out, cap, "login");
	return out;
}

static void copy_msg(char *msg, size_t cap, const char *text) {
	if (!msg || cap == 0)
		return;
	snprintf(msg, cap, "%s", text ? text : "");
}

static int auth_conv(int n, const struct pam_message **msgs,
		struct pam_response **resp, void *data) {
	const struct lock_auth_ctx *ctx = data;
	if (n <= 0 || !msgs || !resp || !ctx)
		return PAM_CONV_ERR;
	if (n > PAM_MAX_NUM_MSG)
		return PAM_CONV_ERR;
	struct pam_response *replies = calloc((size_t)n, sizeof(*replies));
	if (!replies)
		return PAM_BUF_ERR;
	for (int i = 0; i < n; i++) {
		const struct pam_message *m = msgs[i];
		if (!m)
			continue;
		switch (m->msg_style) {
		case PAM_PROMPT_ECHO_OFF:
			replies[i].resp = strdup(ctx->password);
			break;
		case PAM_PROMPT_ECHO_ON:
			replies[i].resp = strdup(ctx->user);
			break;
		case PAM_ERROR_MSG:
		case PAM_TEXT_INFO:
			/* Display text is deliberately not echoed to the lock UI or logs. */
			replies[i].resp = NULL;
			break;
		default:
			for (int j = 0; j < n; j++) {
				if (replies[j].resp) {
					lock_wipe(replies[j].resp, strlen(replies[j].resp));
					free(replies[j].resp);
				}
			}
			free(replies);
			return PAM_CONV_ERR;
		}
		if (m->msg_style != PAM_PROMPT_ECHO_ON &&
				m->msg_style != PAM_PROMPT_ECHO_OFF &&
				(replies[i].resp == NULL)) {
			/* info/error messages need no response */
		}
		if ((m->msg_style == PAM_PROMPT_ECHO_OFF ||
				m->msg_style == PAM_PROMPT_ECHO_ON) && !replies[i].resp) {
			for (int j = 0; j < n; j++) {
				if (replies[j].resp) {
					lock_wipe(replies[j].resp, strlen(replies[j].resp));
					free(replies[j].resp);
				}
			}
			free(replies);
			return PAM_BUF_ERR;
		}
		/* PAM owns response strings and is expected to wipe/free them. */
	}
	*resp = replies;
	return PAM_SUCCESS;
}

enum lock_auth_code lock_auth_verify(const struct lock_auth_ctx *ctx,
		char *msg, size_t msgcap) {
	copy_msg(msg, msgcap, "");
	if (!ctx || !ctx->user[0]) {
		copy_msg(msg, msgcap, "Authentication unavailable");
		return LOCK_AUTH_ERROR;
	}
	struct pam_conv conv = { .conv = auth_conv, .appdata_ptr = (void *)ctx };
	pam_handle_t *pamh = NULL;
	int rc;
	if (ctx->confdir[0])
		rc = pam_start_confdir(ctx->service[0] ? ctx->service : "login",
			ctx->user, &conv, ctx->confdir, &pamh);
	else
		rc = pam_start(ctx->service[0] ? ctx->service : "login",
			ctx->user, &conv, &pamh);
	if (rc != PAM_SUCCESS || !pamh) {
		copy_msg(msg, msgcap, "Authentication unavailable");
		return LOCK_AUTH_ERROR;
	}
	rc = pam_authenticate(pamh, PAM_SILENT | PAM_DISALLOW_NULL_AUTHTOK);
	if (rc == PAM_SUCCESS)
		rc = pam_acct_mgmt(pamh, PAM_SILENT);
	int end_rc = pam_end(pamh, rc);
	(void)end_rc;
	if (rc == PAM_SUCCESS) {
		copy_msg(msg, msgcap, "");
		return LOCK_AUTH_OK;
	}
	switch (rc) {
	case PAM_AUTH_ERR:
	case PAM_CRED_INSUFFICIENT:
	case PAM_USER_UNKNOWN:
	case PAM_MAXTRIES:
		copy_msg(msg, msgcap, "Incorrect password. Try again.");
		return LOCK_AUTH_DENIED;
	case PAM_ACCT_EXPIRED:
	case PAM_PERM_DENIED:
		copy_msg(msg, msgcap, "This account cannot be unlocked right now.");
		return LOCK_AUTH_DENIED;
	case PAM_NEW_AUTHTOK_REQD:
		copy_msg(msg, msgcap, "The account password needs to be changed.");
		return LOCK_AUTH_DENIED;
	default:
		copy_msg(msg, msgcap, "Authentication unavailable");
		return LOCK_AUTH_ERROR;
	}
}

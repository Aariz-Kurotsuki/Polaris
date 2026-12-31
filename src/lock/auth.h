#ifndef POLARIS_LOCK_AUTH_H
#define POLARIS_LOCK_AUTH_H

#include <stddef.h>

/* PAM verification for polaris-lock. The password is only ever in memory and
 * is owned by the caller's auth context; nothing is stored or logged. */
enum lock_auth_code {
	LOCK_AUTH_OK = 0,
	LOCK_AUTH_DENIED,
	LOCK_AUTH_ERROR,
};

struct lock_auth_ctx {
	char user[64];
	char password[256];
	char service[64];
	char confdir[512]; /* test-only alternate PAM config directory; "" = system */
};

/* Fills out with the PAM service name to use: an explicit non-empty name wins;
 * otherwise "polaris-lock" when that service file exists as a readable regular
 * file in confdir (or /etc/pam.d when confdir is empty), else "login". Returns
 * out (empty string only when out is NULL/cap is 0). */
const char *lock_pam_service_resolve(const char *confdir, const char *explicit_name,
	char *out, size_t cap);

/* Runs pam_authenticate + pam_acct_mgmt for ctx->user. On return msg (when
 * non-empty) is a short generic message safe to show on the lock screen; it
 * never contains the password or raw PAM prompt text. */
enum lock_auth_code lock_auth_verify(const struct lock_auth_ctx *ctx,
	char *msg, size_t msgcap);

/* Zeroes memory in a way the compiler may not elide. */
void lock_wipe(void *p, size_t n);

#endif

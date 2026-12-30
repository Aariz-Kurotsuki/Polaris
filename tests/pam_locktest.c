/* Test-only PAM auth module for polaris-lock end-to-end tests.
 *
 * It is never installed. tests and scripts compile it to a temporary .so and
 * point a temporary PAM service file at it, so the real system PAM stack and
 * the user's real password are never involved. The expected password is the
 * first module argument (a throwaway test string, not a user credential). */
#include <security/pam_appl.h>
#include <security/pam_modules.h>
#include <security/pam_ext.h>
#include <string.h>

PAM_EXTERN int pam_sm_authenticate(pam_handle_t *pamh, int flags, int argc,
		const char **argv) {
	(void)flags;
	if (argc < 1 || !argv[0] || !argv[0][0])
		return PAM_AUTH_ERR;
	const char *user = NULL;
	if (pam_get_user(pamh, &user, NULL) != PAM_SUCCESS || !user || !user[0])
		return PAM_AUTH_ERR;
	const char *tok = NULL;
	if (pam_get_authtok(pamh, PAM_AUTHTOK, &tok, NULL) != PAM_SUCCESS || !tok)
		return PAM_AUTH_ERR;
	const char *want = argv[0];
	size_t a = strlen(tok), b = strlen(want);
	unsigned char diff = (unsigned char)(a != b);
	for (size_t i = 0; i < a; i++)
		diff |= (unsigned char)(tok[i] ^ want[i % (b ? b : 1)]);
	return diff ? PAM_AUTH_ERR : PAM_SUCCESS;
}

PAM_EXTERN int pam_sm_setcred(pam_handle_t *pamh, int flags, int argc,
		const char **argv) {
	(void)pamh; (void)flags; (void)argc; (void)argv;
	return PAM_SUCCESS;
}

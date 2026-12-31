#include "test.h"
#include "config.h"
#include "lockcore.h"
#include "auth.h"
#include "stats.h"
#include "util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool near(double a, double b) {
	return fabs(a - b) < 0.02;
}

static bool rect_inside(const struct lock_rect *r, double w, double h) {
	return r->x >= -0.01 && r->y >= -0.01 && r->w > 0 && r->h > 0 &&
		r->x + r->w <= w + 0.01 && r->y + r->h <= h + 0.01;
}

static bool rect_overlap(const struct lock_rect *a, const struct lock_rect *b) {
	return a->x < b->x + b->w && a->x + a->w > b->x &&
		a->y < b->y + b->h && a->y + a->h > b->y;
}

static void test_config(void) {
	struct pconfig c;
	pconfig_defaults(&c);
	CHECK_STR(c.lock_quote, LOCK_QUOTE_DEFAULT);
	CHECK(c.lock_show_monitor);
	CHECK(c.lock_show_session);
	CHECK(c.lock_show_power);

	CHECK(pconfig_apply_kv(&c, "lock_quote", "  Keep looking up  "));
	CHECK_STR(c.lock_quote, "Keep looking up");
	CHECK(pconfig_apply_kv(&c, "lock_quote", "One\tTwo"));
	CHECK_STR(c.lock_quote, "One Two");
	char big[400];
	memset(big, 'x', sizeof(big) - 1);
	big[sizeof(big) - 1] = 0;
	CHECK(pconfig_apply_kv(&c, "lock_quote", big));
	CHECK(strlen(c.lock_quote) == LOCK_QUOTE_MAX - 1);
	CHECK(pconfig_apply_kv(&c, "lock_show_monitor", "off"));
	CHECK(!c.lock_show_monitor);
	CHECK(pconfig_apply_kv(&c, "lock_show_session", "off"));
	CHECK(!c.lock_show_session);
	CHECK(pconfig_apply_kv(&c, "lock_show_power", "off"));
	CHECK(!c.lock_show_power);
	CHECK(pconfig_apply_kv(&c, "lock_show_power", "on"));
	CHECK(c.lock_show_power);

	char buf[300];
	CHECK(pconfig_format_value(&c, "lock_quote", buf, sizeof(buf)));
	CHECK(strlen(buf) == LOCK_QUOTE_MAX - 1);
	CHECK(pconfig_format_value(&c, "lock_show_monitor", buf, sizeof(buf)));
	CHECK_STR(buf, "off");
	CHECK(pconfig_format_value(&c, "lock_show_session", buf, sizeof(buf)));
	CHECK_STR(buf, "off");
	CHECK(pconfig_format_value(&c, "lock_show_power", buf, sizeof(buf)));
	CHECK_STR(buf, "on");

	/* Separate lock background: defaults preserve the current look, fit is
	 * validated, dim clamps to 0..90 and values format for the settings UI. */
	CHECK_STR(c.lock_background, "");
	CHECK_STR(c.lock_background_fit, "cover");
	CHECK(c.lock_background_dim == 0);
	CHECK(!c.lock_background_blur);
	CHECK(pconfig_apply_kv(&c, "lock_background", "/tmp/night.png"));
	CHECK_STR(c.lock_background, "/tmp/night.png");
	CHECK(pconfig_apply_kv(&c, "lock_background_fit", "CONTAIN"));
	CHECK_STR(c.lock_background_fit, "contain");
	CHECK(pconfig_apply_kv(&c, "lock_background_fit", "bogus") == false);
	CHECK_STR(c.lock_background_fit, "contain");
	CHECK(pconfig_apply_kv(&c, "lock_background_dim", "120"));
	CHECK(c.lock_background_dim == 90);
	CHECK(pconfig_apply_kv(&c, "lock_background_dim", "-4"));
	CHECK(c.lock_background_dim == 0);
	CHECK(pconfig_apply_kv(&c, "lock_background_dim", "35"));
	CHECK(c.lock_background_dim == 35);
	CHECK(pconfig_apply_kv(&c, "lock_background_blur", "on"));
	CHECK(c.lock_background_blur);
	CHECK(pconfig_format_value(&c, "lock_background", buf, sizeof(buf)));
	CHECK_STR(buf, "/tmp/night.png");
	CHECK(pconfig_format_value(&c, "lock_background_fit", buf, sizeof(buf)));
	CHECK_STR(buf, "contain");
	CHECK(pconfig_format_value(&c, "lock_background_dim", buf, sizeof(buf)));
	CHECK_STR(buf, "35");
	CHECK(pconfig_format_value(&c, "lock_background_blur", buf, sizeof(buf)));
	CHECK_STR(buf, "on");

	/* Lock keys round-trip through an isolated config file. */
	char tmpl[] = "/tmp/polaris-lockcfg-XXXXXX";
	char *dir = mkdtemp(tmpl);
	CHECK(dir != NULL);
	if (!dir)
		return;
	char path[256];
	snprintf(path, sizeof(path), "%s/config", dir);
	CHECK(write_file_atomic_str(path,
		"lock_quote = Midnight, keep the stars close.\n"
		"lock_show_monitor = off\n"
		"lock_show_session = off\n"
		"lock_show_power = off\n"
		"lock_background = /tmp/nebula.png\n"
		"lock_background_fit = tile\n"
		"lock_background_dim = 40\n"
		"lock_background_blur = on\n"));
	struct pconfig loaded;
	pconfig_defaults(&loaded);
	CHECK(pconfig_load(&loaded, path));
	CHECK_STR(loaded.lock_quote, "Midnight, keep the stars close.");
	CHECK(!loaded.lock_show_monitor);
	CHECK(!loaded.lock_show_session);
	CHECK(!loaded.lock_show_power);
	CHECK_STR(loaded.lock_background, "/tmp/nebula.png");
	CHECK_STR(loaded.lock_background_fit, "tile");
	CHECK(loaded.lock_background_dim == 40);
	CHECK(loaded.lock_background_blur);
	unlink(path);
	rmdir(dir);
}

static void test_layout(void) {
	struct lock_layout l;
	lock_layout_compute(1920, 1080, 1.0, &l);
	CHECK(near(l.s, 1.0));
	CHECK(near(l.U, 1920.0) && near(l.V, 1080.0));
	CHECK(l.side);
	CHECK(near(l.seal_x, 960.0));
	CHECK(near(l.seal_y, 0.73 * 1080.0));
	CHECK(near(l.seal_r, 72.0));

	/* Reference layout: brand top-left, clock/date/tagline stack top-centre
	 * above the seal, hint + chevron directly under the closed seal. */
	CHECK(near(l.brand_x, LOCK_CARD_MARGIN * l.s));
	CHECK(l.brand_y > 0 && l.brand_y < l.clock_y + l.clock_h);
	CHECK(near(l.clock_x, 960.0));
	CHECK(l.clock_y > 0 && l.clock_y < l.seal_y - l.seal_r);
	CHECK(l.date_y > l.clock_y + l.clock_h);
	CHECK(l.tag_y > l.date_y);
	CHECK(l.tag_y + 20.0 < l.seal_y - l.seal_r);
	CHECK(near(l.tag_w, 420.0));
	CHECK(l.hint_seal_y > l.seal_y + l.seal_r);
	CHECK(l.hint_seal_y < l.prompt.y);
	CHECK(l.chevron_seal_y > l.hint_seal_y);

	/* The prompt opens under the seal and the hint/chevron glide under it. */
	CHECK(l.prompt.y > l.seal_y + l.seal_r);
	CHECK(l.hint_y > l.prompt.y + l.prompt.h);
	CHECK(l.chevron_y > l.hint_y);
	CHECK(l.chevron_y < 1080.0);

	CHECK(rect_inside(&l.monitor, 1920, 1080));
	CHECK(rect_inside(&l.quote_card, 1920, 1080));
	CHECK(rect_inside(&l.session, 1920, 1080));
	CHECK(rect_inside(&l.prompt, 1920, 1080));
	CHECK(rect_inside(&l.menu, 1920, 1080));
	CHECK(rect_inside(&l.power_btn, 1920, 1080));
	CHECK(rect_inside(&l.confirm, 1920, 1080));

	/* Compact side cards: SYSTEM + quote on the left, SESSION bottom-right,
	 * all clear of the centre column and of each other. */
	CHECK(near(l.monitor.w, LOCK_CARD_W));
	CHECK(near(l.monitor.h, LOCK_CARD_MONITOR_H));
	CHECK(near(l.quote_card.w, LOCK_CARD_W));
	CHECK(near(l.quote_card.h, LOCK_CARD_QUOTE_H));
	CHECK(near(l.session.w, LOCK_CARD_W));
	CHECK(near(l.session.h, LOCK_CARD_SESSION_H));
	CHECK(near(l.monitor.x, LOCK_CARD_MARGIN * l.s));
	CHECK(near(l.quote_card.x, LOCK_CARD_MARGIN * l.s));
	CHECK(near(l.monitor.y, 0.31 * 1080.0 * l.s));
	CHECK(near(l.quote_card.y + l.quote_card.h,
		1080.0 - LOCK_CARD_BOTTOM * l.s));
	CHECK(near(l.session.x + l.session.w, 1920.0 - LOCK_CARD_MARGIN * l.s));
	CHECK(near(l.session.y + l.session.h, 1080.0 - LOCK_CARD_BOTTOM * l.s));
	CHECK(l.monitor.y + l.monitor.h < l.quote_card.y);
	CHECK(l.monitor.x + l.monitor.w < l.seal_x - l.seal_r);
	CHECK(l.quote_card.x + l.quote_card.w < l.prompt.x);
	CHECK(l.session.x > l.prompt.x + l.prompt.w);
	CHECK(!rect_overlap(&l.monitor, &l.quote_card));
	CHECK(!rect_overlap(&l.monitor, &l.prompt));
	CHECK(!rect_overlap(&l.quote_card, &l.prompt));
	CHECK(!rect_overlap(&l.session, &l.prompt));
	CHECK(!rect_overlap(&l.monitor, &l.session));
	CHECK(!rect_overlap(&l.quote_card, &l.session));
	CHECK(!rect_overlap(&l.menu, &l.prompt));
	CHECK(!rect_overlap(&l.menu, &l.power_btn));

	/* The power button sits in the SESSION card's bottom-right corner. */
	CHECK(near(l.power_btn.w, LOCK_POWER_BTN));
	CHECK(near(l.power_btn.h, LOCK_POWER_BTN));
	CHECK(l.power_btn.x >= l.session.x && l.power_btn.y >= l.session.y);
	CHECK(l.power_btn.x + l.power_btn.w <= l.session.x + l.session.w + 0.01);
	CHECK(l.power_btn.y + l.power_btn.h <= l.session.y + l.session.h + 0.01);
	CHECK(near(l.power_btn.x + l.power_btn.w,
		l.session.x + l.session.w - 14.0 * l.s));
	CHECK(near(l.power_btn.y + l.power_btn.h,
		l.session.y + l.session.h - 14.0 * l.s));

	/* Tagline is a fixed constant, independent of the user quote. */
	CHECK_STR(LOCK_TAGLINE, "Beyond the desktop");

	/* Hit-testing uses the same geometry as drawing. */
	double cx = l.seal_x, cy = l.seal_y;
	CHECK(lock_hit_seal(&l, cx, cy));
	CHECK(lock_hit_seal(&l, cx + l.seal_r, cy));
	CHECK(!lock_hit_seal(&l, cx + l.seal_r * 1.3, cy));
	CHECK(!lock_hit_seal(&l, 10, 10));
	CHECK(!lock_hit_seal(&l, cx, cy + l.seal_r * 1.5));

	CHECK(lock_hit_power(&l, l.power_btn.x + l.power_btn.w / 2.0,
		l.power_btn.y + l.power_btn.h / 2.0));
	CHECK(!lock_hit_power(&l, l.seal_x, l.seal_y));

	for (int i = 0; i < LOCK_MENU_ITEMS; i++) {
		double mx = l.menu_items[i].x + l.menu_items[i].w / 2.0;
		double my = l.menu_items[i].y + l.menu_items[i].h / 2.0;
		CHECK(lock_hit_menu_item(&l, mx, my) == i);
	}
	CHECK(lock_hit_menu_item(&l, l.seal_x, l.seal_y) == -1);
	CHECK(lock_hit_menu_item(&l, l.menu.x - 2.0, l.menu.y + 2.0) == -1);

	CHECK(lock_hit_confirm(&l, l.confirm_cancel.x + l.confirm_cancel.w / 2.0,
		l.confirm_cancel.y + l.confirm_cancel.h / 2.0) == 1);
	CHECK(lock_hit_confirm(&l, l.confirm_ok.x + l.confirm_ok.w / 2.0,
		l.confirm_ok.y + l.confirm_ok.h / 2.0) == 2);
	CHECK(lock_hit_confirm(&l, l.seal_x, l.seal_y) == 0);
	CHECK(l.confirm_ok.x > l.confirm_cancel.x + l.confirm_cancel.w);

	/* ui_scale is clamped to 0.75..1.25 so extreme values never collide. */
	lock_layout_compute(1920, 1080, 2.0, &l);
	CHECK(near(l.s, 1.25));
	CHECK(near(l.U, 1536.0));
	CHECK(near(l.seal_x, 960.0));
	CHECK(l.prompt.y > l.seal_y + l.seal_r);
	CHECK(l.chevron_y < 1080.0);
	CHECK(rect_inside(&l.power_btn, 1920, 1080));
	CHECK(rect_inside(&l.menu, 1920, 1080));
	CHECK(rect_inside(&l.prompt, 1920, 1080));
	CHECK(rect_inside(&l.quote_card, 1920, 1080));
	CHECK(rect_inside(&l.confirm, 1920, 1080));
	CHECK(!rect_overlap(&l.session, &l.prompt));
	CHECK(!rect_overlap(&l.quote_card, &l.prompt));

	lock_layout_compute(1920, 1080, 0.1, &l);
	CHECK(near(l.s, 0.75));
	CHECK(near(l.U, 2560.0));
	CHECK(near(l.seal_x, 960.0));
	CHECK(rect_inside(&l.power_btn, 1920, 1080));

	/* Large UI scale on a small output: prompt, hint and popups still fit. */
	lock_layout_compute(1280, 720, 1.25, &l);
	CHECK(rect_inside(&l.prompt, 1280, 720));
	CHECK(rect_inside(&l.menu, 1280, 720));
	CHECK(rect_inside(&l.confirm, 1280, 720));
	CHECK(rect_inside(&l.power_btn, 1280, 720));
	CHECK(rect_inside(&l.monitor, 1280, 720));
	CHECK(rect_inside(&l.quote_card, 1280, 720));
	CHECK(rect_inside(&l.session, 1280, 720));
	CHECK(l.prompt.y > l.seal_y + l.seal_r);
	CHECK(l.chevron_y < 720.0);
	CHECK(!rect_overlap(&l.session, &l.prompt));
	CHECK(!rect_overlap(&l.menu, &l.prompt));

	/* With the clamped UI scale the design width is always at least 1536
	 * units, so the side cards still fit on a tall/narrow surface. */
	lock_layout_compute(1280, 1600, 1.0, &l);
	CHECK(near(l.s, 1280.0 / 1920.0));
	CHECK(near(l.U, 1920.0));
	CHECK(l.side);
	CHECK(near(l.seal_y, 0.73 * 2400.0 * l.s));
	CHECK(rect_inside(&l.prompt, 1280, 1600));
	CHECK(rect_inside(&l.power_btn, 1280, 1600));
	CHECK(rect_inside(&l.monitor, 1280, 1600));
	CHECK(rect_inside(&l.quote_card, 1280, 1600));
	CHECK(rect_inside(&l.session, 1280, 1600));
	CHECK(rect_inside(&l.menu, 1280, 1600));
	CHECK(rect_inside(&l.confirm, 1280, 1600));
	CHECK(l.chevron_y < 1600.0);
	CHECK(!rect_overlap(&l.monitor, &l.quote_card));
	CHECK(!rect_overlap(&l.power_btn, &l.menu));
	CHECK(!rect_overlap(&l.session, &l.prompt));

	/* Zero and invalid sizes never produce NaN hit testing. */
	struct lock_layout z;
	lock_layout_compute(0, 0, 1.0, &z);
	CHECK(z.s == 0.0);
	CHECK(!lock_hit_seal(&z, 0, 0));
	CHECK(!lock_hit_power(&z, 0, 0));
	CHECK(lock_hit_menu_item(&z, 0, 0) == -1);
	CHECK(lock_hit_confirm(&z, 0, 0) == 1 - 1);
}

static void test_low_battery(void) {
	struct lock_stats st;
	memset(&st, 0, sizeof(st));
	CHECK(!lock_stats_low_battery(NULL));
	CHECK(!lock_stats_low_battery(&st)); /* no battery */
	st.has_battery = true;
	st.battery_pct = 10;
	CHECK(lock_stats_low_battery(&st)); /* discharging */
	st.ac = true;
	CHECK(!lock_stats_low_battery(&st)); /* plugged in, flat pack */
	st.ac = false;
	st.charging = true;
	CHECK(!lock_stats_low_battery(&st));
	st.charging = false;
	st.battery_pct = 16;
	CHECK(!lock_stats_low_battery(&st));
}

static void test_formats(void) {
	char buf[64];
	lock_format_uptime(0, buf, sizeof(buf));
	CHECK_STR(buf, "0m");
	lock_format_uptime(59, buf, sizeof(buf));
	CHECK_STR(buf, "0m");
	lock_format_uptime(60, buf, sizeof(buf));
	CHECK_STR(buf, "1m");
	lock_format_uptime(3599, buf, sizeof(buf));
	CHECK_STR(buf, "59m");
	lock_format_uptime(3600, buf, sizeof(buf));
	CHECK_STR(buf, "1h 00m");
	lock_format_uptime(90061, buf, sizeof(buf));
	CHECK_STR(buf, "1d 1h 01m");
	lock_format_uptime(172800, buf, sizeof(buf));
	CHECK_STR(buf, "2d 0h 00m");

	lock_format_rate(0, buf, sizeof(buf));
	CHECK_STR(buf, "0 B/s");
	lock_format_rate(512, buf, sizeof(buf));
	CHECK_STR(buf, "512 B/s");
	lock_format_rate(-5, buf, sizeof(buf));
	CHECK_STR(buf, "0 B/s");
	lock_format_rate(1536, buf, sizeof(buf));
	CHECK_STR(buf, "1.5 KB/s");
	lock_format_rate(1048576, buf, sizeof(buf));
	CHECK_STR(buf, "1.0 MB/s");
	lock_format_rate(157286400, buf, sizeof(buf));
	CHECK_STR(buf, "150 MB/s");
}

static bool write_pam_service(const char *dir, const char *service, const char *body) {
	char path[700];
	snprintf(path, sizeof(path), "%s/%s", dir, service);
	return write_file_atomic_str(path, body);
}

static void test_pam(void) {
	char tmpl[] = "/tmp/polaris-lockpam-XXXXXX";
	char *dir = mkdtemp(tmpl);
	CHECK(dir != NULL);
	if (!dir)
		return;
	char confdir[400];
	snprintf(confdir, sizeof(confdir), "%s/pam", dir);
	CHECK(mkdir(confdir, 0700) == 0);

	/* Service resolution: dedicated service only when its file exists; an
	 * explicit --pam-service always wins; missing dir falls back to login. */
	char resolved[64];
	CHECK_STR(lock_pam_service_resolve(confdir, NULL, resolved, sizeof(resolved)), "login");
	CHECK_STR(lock_pam_service_resolve("/nonexistent-polaris-pam-dir", NULL,
		resolved, sizeof(resolved)), "login");
	CHECK(write_pam_service(confdir, "polaris-lock", "auth required pam_permit.so\n"));
	CHECK_STR(lock_pam_service_resolve(confdir, NULL, resolved, sizeof(resolved)), "polaris-lock");
	CHECK_STR(lock_pam_service_resolve(confdir, "custom", resolved, sizeof(resolved)), "custom");
	CHECK_STR(lock_pam_service_resolve(confdir, "", resolved, sizeof(resolved)), "polaris-lock");
	char pamlock_path[700];
	snprintf(pamlock_path, sizeof(pamlock_path), "%s/polaris-lock", confdir);
	unlink(pamlock_path);
	CHECK_STR(lock_pam_service_resolve(confdir, NULL, resolved, sizeof(resolved)), "login");

	CHECK(write_pam_service(confdir, "polaris-ok",
		"auth required pam_permit.so\n"
		"account required pam_permit.so\n"
		"session required pam_permit.so\n"));
	CHECK(write_pam_service(confdir, "polaris-no",
		"auth required pam_deny.so\n"
		"account required pam_permit.so\n"
		"session required pam_permit.so\n"));

	char msg[128];
	struct lock_auth_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	snprintf(ctx.user, sizeof(ctx.user), "polaris-test-user");
	snprintf(ctx.password, sizeof(ctx.password), "starlight");
	snprintf(ctx.service, sizeof(ctx.service), "polaris-ok");
	snprintf(ctx.confdir, sizeof(ctx.confdir), "%s", confdir);
	CHECK(lock_auth_verify(&ctx, msg, sizeof(msg)) == LOCK_AUTH_OK);
	CHECK_STR(msg, "");

	snprintf(ctx.service, sizeof(ctx.service), "polaris-no");
	CHECK(lock_auth_verify(&ctx, msg, sizeof(msg)) == LOCK_AUTH_DENIED);
	CHECK(msg[0] != 0);
	CHECK(strstr(msg, "starlight") == NULL);
	CHECK_STR(msg, "Incorrect password. Try again.");

	/* Missing service is an error, not a denial or a crash. */
	snprintf(ctx.service, sizeof(ctx.service), "polaris-missing");
	CHECK(lock_auth_verify(&ctx, msg, sizeof(msg)) == LOCK_AUTH_ERROR);
	CHECK(msg[0] != 0);

	/* No user name never reaches PAM. */
	snprintf(ctx.service, sizeof(ctx.service), "polaris-ok");
	ctx.user[0] = 0;
	CHECK(lock_auth_verify(&ctx, msg, sizeof(msg)) == LOCK_AUTH_ERROR);
	CHECK(msg[0] != 0);

	/* lock_wipe clears every byte. */
	char secret[16];
	memcpy(secret, "verysecret12345", 16);
	lock_wipe(secret, sizeof(secret));
	for (size_t i = 0; i < sizeof(secret); i++)
		CHECK(secret[i] == 0);

	char path[700];
	snprintf(path, sizeof(path), "%s/%s", confdir, "polaris-ok");
	unlink(path);
	snprintf(path, sizeof(path), "%s/%s", confdir, "polaris-no");
	unlink(path);
	rmdir(confdir);
	rmdir(dir);
}

int main(void) {
	test_config();
	test_layout();
	test_low_battery();
	test_formats();
	test_pam();
	TEST_MAIN_END();
}

/* Output frame timing telemetry.
 *
 * Collected in memory all the time (cheap counters); frame_log=on also logs a
 * two-second aggregate and writes a JSON snapshot to <cache>/frame-times.txt.
 * "cpu" is the CPU time spent inside wlr_scene_output_commit, "present" is the
 * delay from that commit returning to the backend's present event for the same
 * commit_seq (monotonic clock). */
#include "server.h"
#include "util.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

static int64_t frame_mono_ns(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static char *frame_json(struct polaris_server *s, uint64_t frames, uint64_t presented,
		uint64_t intervals, uint64_t present_samples, double interval_sum,
		double interval_max, double cpu_sum, double cpu_max, double present_sum,
		double present_max, double window_ms, bool snapshot) {
	struct strbuf sb;
	strbuf_init(&sb);
	double interval_avg = intervals ? interval_sum / (double)intervals : 0.0;
	double cpu_avg = frames ? cpu_sum / (double)frames : 0.0;
	double present_avg = present_samples ? present_sum / (double)present_samples : 0.0;
	double fps = interval_sum > 0.0 ? (double)intervals * 1000.0 / interval_sum : 0.0;
	strbuf_appendf(&sb, "{\"frames\":%llu,\"presented\":%llu,\"window_ms\":%.0f,"
		"\"fps\":%.1f,\"interval_avg_ms\":%.2f,\"interval_max_ms\":%.2f,"
		"\"cpu_avg_ms\":%.2f,\"cpu_max_ms\":%.2f,"
		"\"present_avg_ms\":%.2f,\"present_max_ms\":%.2f,"
		"\"total_frames\":%llu,\"total_presented\":%llu,"
		"\"snapshot\":%s,\"frame_log\":%s,\"blur_mode\":",
		(unsigned long long)frames, (unsigned long long)presented, window_ms, fps,
		interval_avg, interval_max, cpu_avg, cpu_max,
		present_avg, present_max,
		(unsigned long long)s->frame.total_frames,
		(unsigned long long)s->frame.total_presented,
		snapshot ? "true" : "false", s->config.frame_log ? "true" : "false");
	strbuf_append_json_string(&sb, s->config.blur_mode);
	strbuf_append(&sb, "}");
	return sb.data;
}

static char *frame_text(struct polaris_server *s, uint64_t frames, uint64_t presented,
		uint64_t intervals, uint64_t present_samples, double interval_sum,
		double interval_max, double cpu_sum, double cpu_max, double present_sum,
		double present_max, double window_ms, bool snapshot) {
	struct strbuf sb;
	strbuf_init(&sb);
	double interval_avg = intervals ? interval_sum / (double)intervals : 0.0;
	double cpu_avg = frames ? cpu_sum / (double)frames : 0.0;
	double present_avg = present_samples ? present_sum / (double)present_samples : 0.0;
	double fps = interval_sum > 0.0 ? (double)intervals * 1000.0 / interval_sum : 0.0;
	strbuf_appendf(&sb, "window_ms %.0f\nframes %llu\npresented %llu\nfps %.1f\n"
		"interval_ms avg %.2f max %.2f\ncpu_ms avg %.2f max %.2f\n"
		"present_ms avg %.2f max %.2f\ntotal_frames %llu\ntotal_presented %llu\n"
		"snapshot %s\nframe_log %s\nblur_mode %s\n",
		window_ms, (unsigned long long)frames, (unsigned long long)presented, fps,
		interval_avg, interval_max, cpu_avg, cpu_max, present_avg, present_max,
		(unsigned long long)s->frame.total_frames,
		(unsigned long long)s->frame.total_presented,
		snapshot ? "yes" : "no", s->config.frame_log ? "on" : "off",
		s->config.blur_mode);
	return sb.data;
}

static void frame_write_snapshot(struct polaris_server *s, const char *json) {
	if (!s || !json)
		return;
	char *dir = polaris_cache_dir();
	if (!dir)
		return;
	if (!mkdir_p(dir, 0700)) {
		free(dir);
		return;
	}
	char *path = path_join(dir, "frame-times.txt");
	if (path) {
		if (!write_file_atomic_nosync_str(path, json))
			LOG_WARN("could not write %s", path);
		free(path);
	}
	free(dir);
}

static void frame_flush(struct polaris_server *s, bool log_it) {
	if (!s)
		return;
	struct polaris_frame_stats *f = &s->frame;
	int64_t now = frame_mono_ns();
	if (f->frames == 0) {
		if (log_it)
			f->window_start_ns = now;
		return;
	}
	double window_ms = f->window_start_ns > 0
		? (double)(now - f->window_start_ns) / 1e6 : 2000.0;
	if (window_ms < 1.0)
		window_ms = 1.0;
	/* Fill the finalized snapshot. */
	f->snap_frames = f->frames;
	f->snap_presented = f->presented;
	f->snap_fps = f->interval_sum_ms > 0.0
		? (double)f->intervals * 1000.0 / f->interval_sum_ms : 0.0;
	f->snap_interval_avg_ms = f->intervals
		? f->interval_sum_ms / (double)f->intervals : 0.0;
	f->snap_interval_max_ms = f->interval_max_ms;
	f->snap_cpu_avg_ms = f->cpu_sum_ms / (double)f->frames;
	f->snap_cpu_max_ms = f->cpu_max_ms;
	f->snap_present_avg_ms = f->present_samples
		? f->present_sum_ms / (double)f->present_samples : 0.0;
	f->snap_present_max_ms = f->present_max_ms;
	f->snap_window_ms = window_ms;
	f->have_snap = true;
	if (log_it) {
		LOG_INFO("frame-times: window %.1fs frames %llu presented %llu fps %.1f "
			"interval avg %.2f max %.2f ms cpu avg %.2f max %.2f ms "
			"present avg %.2f max %.2f ms",
			window_ms / 1000.0, (unsigned long long)f->snap_frames,
			(unsigned long long)f->snap_presented, f->snap_fps,
			f->snap_interval_avg_ms, f->snap_interval_max_ms,
			f->snap_cpu_avg_ms, f->snap_cpu_max_ms,
			f->snap_present_avg_ms, f->snap_present_max_ms);
		char *json = frame_json(s, f->frames, f->presented, f->intervals,
			f->present_samples, f->interval_sum_ms, f->interval_max_ms,
			f->cpu_sum_ms, f->cpu_max_ms, f->present_sum_ms,
			f->present_max_ms, window_ms, false);
		frame_write_snapshot(s, json);
		free(json);
	}
	/* Start the next window. */
	f->frames = 0;
	f->presented = 0;
	f->intervals = 0;
	f->present_samples = 0;
	f->interval_sum_ms = 0.0;
	f->interval_max_ms = 0.0;
	f->cpu_sum_ms = 0.0;
	f->cpu_max_ms = 0.0;
	f->present_sum_ms = 0.0;
	f->present_max_ms = 0.0;
	f->window_start_ns = now;
}

static int frame_timer_cb(void *data) {
	struct polaris_server *s = data;
	if (!s || !s->running || s->terminating)
		return 0;
	frame_flush(s, true);
	if (s->frame.timer && s->config.frame_log)
		wl_event_source_timer_update(s->frame.timer, 2000);
	return 0;
}

void server_frame_init(struct polaris_server *s) {
	if (!s)
		return;
	memset(&s->frame, 0, sizeof(s->frame));
	if (s->loop)
		s->frame.timer = wl_event_loop_add_timer(s->loop, frame_timer_cb, s);
	server_frame_apply_config(s);
}

void server_frame_fini(struct polaris_server *s) {
	if (!s)
		return;
	if (s->frame.timer) {
		wl_event_source_remove(s->frame.timer);
		s->frame.timer = NULL;
	}
}

void server_frame_apply_config(struct polaris_server *s) {
	if (!s)
		return;
	if (!s->frame.window_start_ns)
		s->frame.window_start_ns = frame_mono_ns();
	if (s->frame.timer)
		wl_event_source_timer_update(s->frame.timer,
			s->config.frame_log ? 2000 : 0);
}

void server_frame_note_commit(struct polaris_server *s, struct polaris_output *o,
		double cpu_ms, double interval_ms) {
	(void)o;
	if (!s)
		return;
	struct polaris_frame_stats *f = &s->frame;
	if (!f->window_start_ns)
		f->window_start_ns = frame_mono_ns();
	if (cpu_ms < 0.0 || cpu_ms > 10000.0)
		cpu_ms = cpu_ms < 0.0 ? 0.0 : 10000.0;
	f->frames++;
	f->total_frames++;
	f->cpu_sum_ms += cpu_ms;
	if (cpu_ms > f->cpu_max_ms)
		f->cpu_max_ms = cpu_ms;
	f->last_cpu_ms = cpu_ms;
	f->last_interval_ms = interval_ms > 0.0 ? interval_ms : 0.0;
	f->last_fps = interval_ms > 0.0 ? 1000.0 / interval_ms : 0.0;
	f->have_last = true;
	if (interval_ms > 0.0) {
		f->intervals++;
		f->interval_sum_ms += interval_ms;
		if (interval_ms > f->interval_max_ms)
			f->interval_max_ms = interval_ms;
	}
}

void server_frame_note_present(struct polaris_server *s, struct polaris_output *o,
		double present_ms, bool presented) {
	(void)o;
	if (!s || !presented)
		return;
	struct polaris_frame_stats *f = &s->frame;
	if (present_ms < 0.0)
		present_ms = 0.0;
	if (present_ms > 10000.0)
		present_ms = 10000.0;
	f->presented++;
	f->total_presented++;
	f->present_samples++;
	f->present_sum_ms += present_ms;
	if (present_ms > f->present_max_ms)
		f->present_max_ms = present_ms;
	f->last_present_ms = present_ms;
}

char *server_frame_times_text(struct polaris_server *s, bool json) {
	if (!s)
		return NULL;
	struct polaris_frame_stats *f = &s->frame;
	if (f->frames == 0 && f->have_snap) {
		/* Report the last finalized window; synthesize its sums from averages. */
		return json
			? xasprintf("{\"frames\":%llu,\"presented\":%llu,\"window_ms\":%.0f,"
				"\"fps\":%.1f,\"interval_avg_ms\":%.2f,\"interval_max_ms\":%.2f,"
				"\"cpu_avg_ms\":%.2f,\"cpu_max_ms\":%.2f,"
				"\"present_avg_ms\":%.2f,\"present_max_ms\":%.2f,"
				"\"total_frames\":%llu,\"total_presented\":%llu,"
				"\"snapshot\":true,\"frame_log\":%s,\"blur_mode\":%s}",
				(unsigned long long)f->snap_frames,
				(unsigned long long)f->snap_presented, f->snap_window_ms,
				f->snap_fps, f->snap_interval_avg_ms, f->snap_interval_max_ms,
				f->snap_cpu_avg_ms, f->snap_cpu_max_ms,
				f->snap_present_avg_ms, f->snap_present_max_ms,
				(unsigned long long)f->total_frames,
				(unsigned long long)f->total_presented,
				s->config.frame_log ? "true" : "false", s->config.blur_mode)
			: xasprintf("window_ms %.0f\nframes %llu\npresented %llu\nfps %.1f\n"
				"interval_ms avg %.2f max %.2f\ncpu_ms avg %.2f max %.2f\n"
				"present_ms avg %.2f max %.2f\ntotal_frames %llu\ntotal_presented %llu\n"
				"snapshot yes\nframe_log %s\nblur_mode %s\n",
				f->snap_window_ms, (unsigned long long)f->snap_frames,
				(unsigned long long)f->snap_presented, f->snap_fps,
				f->snap_interval_avg_ms, f->snap_interval_max_ms,
				f->snap_cpu_avg_ms, f->snap_cpu_max_ms,
				f->snap_present_avg_ms, f->snap_present_max_ms,
				(unsigned long long)f->total_frames,
				(unsigned long long)f->total_presented,
				s->config.frame_log ? "on" : "off", s->config.blur_mode);
	}
	int64_t now = frame_mono_ns();
	double window_ms = f->window_start_ns > 0
		? (double)(now - f->window_start_ns) / 1e6 : 0.0;
	if (window_ms < 1.0)
		window_ms = 1.0;
	if (json)
		return frame_json(s, f->frames, f->presented, f->intervals,
			f->present_samples, f->interval_sum_ms, f->interval_max_ms,
			f->cpu_sum_ms, f->cpu_max_ms, f->present_sum_ms,
			f->present_max_ms, window_ms, false);
	return frame_text(s, f->frames, f->presented, f->intervals,
		f->present_samples, f->interval_sum_ms, f->interval_max_ms,
		f->cpu_sum_ms, f->cpu_max_ms, f->present_sum_ms,
		f->present_max_ms, window_ms, false);
}

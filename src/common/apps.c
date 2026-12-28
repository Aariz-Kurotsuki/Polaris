#include "apps.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static const char *const browser_ext[] = {
	"html", "htm", "xhtml", "xht", NULL
};

static const char *const editor_ext[] = {
	"txt", "text", "md", "markdown", "rst", "log", "nfo", "me",
	"c", "h", "cc", "cpp", "cxx", "hpp", "hh", "hxx", "ipp", "inl", "m", "mm",
	"rs", "go", "py", "pyw", "rb", "pl", "pm", "lua", "tcl", "php",
	"js", "mjs", "cjs", "jsx", "ts", "tsx", "css", "scss", "sass", "less",
	"json", "jsonc", "json5", "yaml", "yml", "toml", "ini", "cfg", "conf", "env",
	"xml", "csv", "tsv", "diff", "patch", "tex", "org", "srt", "vtt", "sql",
	"graphql", "gql", "proto", "cmake", "mk", "gitignore", "gitattributes",
	"editorconfig", "service", "socket", "rules",
	"sh", "bash", "zsh", "fish", "ksh", "awk", "sed",
	NULL
};

/* Known non-text formats: never sniffed, always handed to xdg-open. */
static const char *const binary_ext[] = {
	"png", "jpg", "jpeg", "gif", "webp", "bmp", "tif", "tiff", "ico", "svg",
	"pdf", "ps", "eps", "xps",
	"mp3", "flac", "ogg", "oga", "opus", "wav", "m4a", "aac", "wma",
	"mp4", "mkv", "webm", "avi", "mov", "m4v", "mpg", "mpeg", "3gp",
	"zip", "tar", "gz", "bz2", "xz", "zst", "lz4", "7z", "rar", "jar",
	"deb", "rpm", "apk", "iso", "img", "dmg",
	"doc", "docx", "xls", "xlsx", "ppt", "pptx", "odt", "ods", "odp", "rtf", "epub",
	"ttf", "otf", "woff", "woff2", "pfb",
	"so", "o", "a", "bin", "exe", "dll", "class", "pyc", "wasm", "db",
	"sqlite", "sqlite3",
	NULL
};

/* Extension-less (or dot-file) names that are always text. */
static const char *const editor_names[] = {
	"makefile", "gnumakefile", "dockerfile", "containerfile", "justfile",
	"vagrantfile", "readme", "license", "licence", "copying", "notice",
	"changelog", "authors", "contributors", "todo", "install",
	NULL
};

static bool in_list(const char *const *list, const char *s) {
	if (!list || !s)
		return false;
	for (int i = 0; list[i]; i++) {
		if (strcasecmp(list[i], s) == 0)
			return true;
	}
	return false;
}

int papps_kind_from_name(const char *name, bool is_dir) {
	if (!name || !*name)
		return PAPPS_KIND_OTHER;
	if (is_dir)
		return PAPPS_KIND_DIRECTORY;
	const char *base = strrchr(name, '/');
	base = base ? base + 1 : name;
	if (!*base)
		return PAPPS_KIND_OTHER;
	const char *dot = strrchr(base, '.');
	if (dot && dot != base && dot[1]) {
		const char *ext = dot + 1;
		if (in_list(browser_ext, ext))
			return PAPPS_KIND_BROWSER;
		if (in_list(editor_ext, ext))
			return PAPPS_KIND_EDITOR;
		if (in_list(binary_ext, ext))
			return PAPPS_KIND_OTHER;
		return PAPPS_KIND_UNKNOWN;
	}
	if (in_list(editor_names, base))
		return PAPPS_KIND_EDITOR;
	return PAPPS_KIND_UNKNOWN;
}

int papps_kind_from_bytes(const unsigned char *data, size_t len) {
	if (!data)
		return PAPPS_KIND_OTHER;
	if (len == 0)
		return PAPPS_KIND_EDITOR;
	/* Documents that look printable in their first bytes. */
	if (len >= 5 && memcmp(data, "%PDF-", 5) == 0)
		return PAPPS_KIND_OTHER;
	if (len >= 4 && memcmp(data, "%!PS", 4) == 0)
		return PAPPS_KIND_OTHER;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = data[i];
		if (c == 0)
			return PAPPS_KIND_OTHER;
		if (c == 0x7f)
			return PAPPS_KIND_OTHER;
		if (c < 0x20) {
			if (c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v')
				continue;
			return PAPPS_KIND_OTHER;
		}
	}
	return PAPPS_KIND_EDITOR;
}

int papps_kind_for_path(const char *path) {
	if (!path || !*path)
		return PAPPS_KIND_OTHER;
	struct stat st;
	if (stat(path, &st) != 0)
		return PAPPS_KIND_OTHER;
	if (S_ISDIR(st.st_mode))
		return PAPPS_KIND_DIRECTORY;
	if (!S_ISREG(st.st_mode))
		return PAPPS_KIND_OTHER;
	int kind = papps_kind_from_name(path, false);
	if (kind != PAPPS_KIND_UNKNOWN)
		return kind;
	FILE *f = fopen(path, "rb");
	if (!f)
		return PAPPS_KIND_OTHER;
	unsigned char buf[512];
	size_t n = fread(buf, 1, sizeof(buf), f);
	fclose(f);
	kind = papps_kind_from_bytes(buf, n);
	return kind == PAPPS_KIND_EDITOR ? PAPPS_KIND_EDITOR : PAPPS_KIND_OTHER;
}

const char *papps_kind_name(int kind) {
	switch (kind) {
	case PAPPS_KIND_DIRECTORY: return "directory";
	case PAPPS_KIND_BROWSER: return "browser";
	case PAPPS_KIND_EDITOR: return "editor";
	case PAPPS_KIND_UNKNOWN: return "unknown";
	default: return "other";
	}
}
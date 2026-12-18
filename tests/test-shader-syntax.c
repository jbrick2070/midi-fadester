/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ASSERT_TRUE(cond)                                                               \
	do {                                                                            \
		if (!(cond)) {                                                          \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			return 1;                                                       \
		}                                                                       \
	} while (0)

/* Overwrites with spaces every "#ifdef MFD_ENABLE_SELF_TEST" block up to its own #endif (nested #if blocks counted),
 * keeping the line breaks. Only a directive that begins its line opens a block: the same words in a comment or a string
 * do not, so they cannot hide the real code after them. */
static void blank_self_test_blocks(char *buf)
{
	char *p = buf;
	while ((p = strstr(p, "#ifdef MFD_ENABLE_SELF_TEST")) != NULL) {
		const char *before = p;
		while (before > buf && (before[-1] == ' ' || before[-1] == '\t')) {
			--before;
		}
		if (before > buf && before[-1] != '\n') {
			p += 6; /* inside a line: not a directive */
			continue;
		}
		int depth = 0;
		char *line = p;
		for (;;) {
			char *eol = strchr(line, '\n');
			const char *t = line;
			while (*t == ' ' || *t == '\t') {
				++t;
			}
			if (*t == '#') {
				++t;
				while (*t == ' ' || *t == '\t') {
					++t;
				}
				if (strncmp(t, "if", 2U) == 0) {
					++depth; /* #if, #ifdef, #ifndef */
				} else if (strncmp(t, "endif", 5U) == 0) {
					--depth;
				}
			}
			const size_t n = eol ? (size_t)(eol - line) : strlen(line);
			memset(line, ' ', n);
			line += n;
			if (!eol) {
				break;
			}
			++line; /* past the line break, which stays */
			if (depth <= 0) {
				break;
			}
		}
		p = line;
	}
}

struct wait_allowance {
	const char *path_suffix;
	const char *token;
	size_t count;
};

static const struct wait_allowance k_wait_allowances[] = {
	{"src/vs/obs/modulator-filter.c", "os_sleep_ms(", 1U},
	{"src/vs/tubester/listener.c", "os_sleep_ms(", 1U},
	{"src/obs/mfd-tbar-jobs.cpp", "wait_until(", 2U},
};

static size_t count_token(const char *buf, const char *token)
{
	const size_t tlen = strlen(token);
	if (tlen == 0U) {
		return 0U;
	}
	size_t count = 0U;
	const char *p = buf;
	while ((p = strstr(p, token)) != NULL) {
		++count;
		p += tlen;
	}
	return count;
}

static bool path_has_suffix(const char *norm_path, const char *suffix)
{
	const size_t plen = strlen(norm_path);
	const size_t slen = strlen(suffix);
	if (plen < slen) {
		return false;
	}
	if (plen > slen && norm_path[plen - slen - 1U] != '/') {
		return false;
	}
	return strcmp(norm_path + plen - slen, suffix) == 0;
}

static bool check_production_source_file(const char *src_path)
{
	FILE *fp = fopen(src_path, "rb");
	if (!fp) {
		fprintf(stderr, "FAIL: cannot open %s\n", src_path);
		return false;
	}
	fseek(fp, 0, SEEK_END);
	long len = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	if (len <= 32L || len >= 1048576L) {
		fprintf(stderr, "FAIL: invalid file length %ld for %s\n", len, src_path);
		fclose(fp);
		return false;
	}
	char *buf = (char *)malloc((size_t)len + 1U);
	if (!buf) {
		fclose(fp);
		return false;
	}
	size_t nread = fread(buf, 1U, (size_t)len, fp);
	fclose(fp);
	if (nread != (size_t)len) {
		free(buf);
		return false;
	}
	buf[len] = '\0';

	if ((unsigned char)buf[0] == 0xEFU && (unsigned char)buf[1] == 0xBBU && (unsigned char)buf[2] == 0xBFU) {
		fprintf(stderr, "FAIL: UTF-8 BOM detected in %s\n", src_path);
		free(buf);
		return false;
	}

	/* The live self-test harness (#ifdef MFD_ENABLE_SELF_TEST ... #endif, only in a build that asks for it) is the
	 * one place that may wait and sleep: its text is not looked at. Everything else in the file is (H-11). */
	blank_self_test_blocks(buf);

	const char *forbidden_tokens[] = {
		"150 ms", "QTimer", "QBasicTimer", "startTimer", "SetTimer", "sleep_for", "Sleep(",
	};
	for (size_t i = 0U; i < sizeof(forbidden_tokens) / sizeof(forbidden_tokens[0]); ++i) {
		if (strstr(buf, forbidden_tokens[i]) != NULL) {
			fprintf(stderr, "FAIL: forbidden token '%s' found in %s\n", forbidden_tokens[i], src_path);
			free(buf);
			return false;
		}
	}

	const size_t path_len = strlen(src_path);
	char *norm_path = (char *)malloc(path_len + 1U);
	if (!norm_path) {
		free(buf);
		return false;
	}
	for (size_t i = 0U; i <= path_len; ++i) {
		norm_path[i] = (src_path[i] == '\\') ? '/' : src_path[i];
	}

	const char *wait_tokens[] = {"os_sleep_ms(", "wait_until(", "wait_for("};
	for (size_t i = 0U; i < sizeof(wait_tokens) / sizeof(wait_tokens[0]); ++i) {
		const char *tok = wait_tokens[i];
		size_t allowed = 0U;
		for (size_t j = 0U; j < sizeof(k_wait_allowances) / sizeof(k_wait_allowances[0]); ++j) {
			if (strcmp(k_wait_allowances[j].token, tok) == 0 &&
			    path_has_suffix(norm_path, k_wait_allowances[j].path_suffix)) {
				allowed = k_wait_allowances[j].count;
				break;
			}
		}
		const size_t found = count_token(buf, tok);
		if (found > allowed) {
			fprintf(stderr, "FAIL: forbidden token '%s' found in %s\n", tok, src_path);
			free(norm_path);
			free(buf);
			return false;
		}
		if (found < allowed) {
			fprintf(stderr, "FAIL: allow-list for '%s' in %s says %zu, found %zu\n", tok, src_path, allowed,
				found);
			free(norm_path);
			free(buf);
			return false;
		}
	}

	free(norm_path);
	free(buf);
	return true;
}

int main(int argc, char **argv)
{
	const char *effect_path = (argc > 1) ? argv[1] : "data/effects/mfd_layer_mixer.effect";
	FILE *fp = fopen(effect_path, "rb");
	ASSERT_TRUE(fp != NULL);

	fseek(fp, 0, SEEK_END);
	long len = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	ASSERT_TRUE(len > 64L && len < 65536L);

	char *buf = (char *)malloc((size_t)len + 1U);
	ASSERT_TRUE(buf != NULL);

	size_t read_bytes = fread(buf, 1U, (size_t)len, fp);
	fclose(fp);
	ASSERT_TRUE(read_bytes == (size_t)len);
	buf[len] = '\0';

	/* Reject UTF-8 BOM */
	ASSERT_TRUE(
		!((unsigned char)buf[0] == 0xEFU && (unsigned char)buf[1] == 0xBBU && (unsigned char)buf[2] == 0xBFU));

	/* Verify required OBS effect uniforms, sampler, entry points, and DrawAlpha technique */
	ASSERT_TRUE(strstr(buf, "uniform float4x4 ViewProj;") != NULL);
	ASSERT_TRUE(strstr(buf, "uniform texture2d image;") != NULL);
	ASSERT_TRUE(strstr(buf, "uniform float opacity") != NULL);
	ASSERT_TRUE(strstr(buf, "sampler_state textureSampler") != NULL);
	ASSERT_TRUE(strstr(buf, "VertData VSDefault(VertData v_in)") != NULL);
	ASSERT_TRUE(strstr(buf, "float4 PSAlpha(VertData v_in) : TARGET") != NULL);
	ASSERT_TRUE(strstr(buf, "return col * clamp(opacity, 0.0, 1.0);") != NULL);
	ASSERT_TRUE(strstr(buf, "technique DrawAlpha") != NULL);
	ASSERT_TRUE(strstr(buf, "vertex_shader = VSDefault(v_in);") != NULL);
	ASSERT_TRUE(strstr(buf, "pixel_shader  = PSAlpha(v_in);") != NULL);

	free(buf);

	/* Verify all supplied production source files have zero UTF-8 BOMs and zero forbidden timer/sleep tokens */
	if (argc > 2) {
		for (int i = 2; i < argc; ++i) {
			ASSERT_TRUE(check_production_source_file(argv[i]));
		}
	} else {
		ASSERT_TRUE(check_production_source_file("src/ui/mfd-settings-dialog.cpp"));
	}

	printf("test-shader-syntax: PASS (%d production files verified)\n", (argc > 2) ? (argc - 2) : 1);
	return 0;
}

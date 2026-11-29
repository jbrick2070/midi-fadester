/*
 * Midi Fadester — test-presence
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The controller-app presence contract (vendor request "presence"): request validation, the TTL clamp, the
 * last-seen bookkeeping and expiry; and the Fadester Desk help link.
 */

#include "core/presence.h"
#include "core/help-url.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define REQUIRE(cond)                                                                   \
	do {                                                                            \
		if (!(cond)) {                                                          \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			return 1;                                                       \
		}                                                                       \
	} while (0)

#define MS(x) ((uint64_t)(x) * 1000000ULL)

static struct mfd_presence_request_in request(const char *app, const char *version, bool has_ttl, double ttl)
{
	struct mfd_presence_request_in in;
	memset(&in, 0, sizeof(in));
	in.has_app = app != NULL;
	in.app_is_string = app != NULL;
	in.app = app;
	in.has_version = version != NULL;
	in.version_is_string = version != NULL;
	in.version = version;
	in.has_ttl = has_ttl;
	in.ttl_is_number = has_ttl;
	in.ttl_ms = ttl;
	return in;
}

static int test_validation(void)
{
	struct mfd_presence_request req;
	struct mfd_presence_request_in in;

	/* the three apps, exactly */
	in = request("streamdeck", "1.5.1", true, 10000.0);
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_OK);
	REQUIRE(req.app == MFD_PRESENCE_STREAMDECK && req.ttl_ms == 10000 && strcmp(req.version, "1.5.1") == 0);
	in = request("opendeck", "2.0", false, 0.0);
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_OK && req.app == MFD_PRESENCE_OPENDECK);
	REQUIRE(req.ttl_ms == MFD_PRESENCE_TTL_DEFAULT_MS); /* left out: the default */
	in = request("companion", NULL, false, 0.0);
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_OK && req.app == MFD_PRESENCE_COMPANION);
	REQUIRE(req.version[0] == '\0'); /* version is optional */

	/* app: missing, another type, unknown, wrong case, empty */
	in = request(NULL, "1", true, 5000.0);
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_ERR_APP);
	in = request("streamdeck", "1", true, 5000.0);
	in.app_is_string = false;
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_ERR_APP);
	in = request("tourbox", "1", true, 5000.0);
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_ERR_APP);
	in = request("StreamDeck", "1", true, 5000.0);
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_ERR_APP);
	in = request("", "1", true, 5000.0);
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_ERR_APP);

	/* version given as another type; ttlMs given as another type */
	in = request("companion", "1", true, 5000.0);
	in.version_is_string = false;
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_ERR_VERSION);
	in = request("companion", "1", true, 5000.0);
	in.ttl_is_number = false;
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_ERR_TTL);

	REQUIRE(strcmp(mfd_presence_error_code(MFD_PRESENCE_OK), "") == 0);
	REQUIRE(strcmp(mfd_presence_error_code(MFD_PRESENCE_ERR_APP), "invalid_app") == 0);
	REQUIRE(strcmp(mfd_presence_error_code(MFD_PRESENCE_ERR_VERSION), "invalid_version") == 0);
	REQUIRE(strcmp(mfd_presence_error_code(MFD_PRESENCE_ERR_TTL), "invalid_parameter") == 0);

	/* ttlMs clamps to 3000..30000; a value that is not finite gives the default */
	REQUIRE(mfd_presence_clamp_ttl_ms(0.0) == 3000);
	REQUIRE(mfd_presence_clamp_ttl_ms(-50.0) == 3000);
	REQUIRE(mfd_presence_clamp_ttl_ms(2999.9) == 3000);
	REQUIRE(mfd_presence_clamp_ttl_ms(3000.0) == 3000);
	REQUIRE(mfd_presence_clamp_ttl_ms(4500.7) == 4500);
	REQUIRE(mfd_presence_clamp_ttl_ms(30000.0) == 30000);
	REQUIRE(mfd_presence_clamp_ttl_ms(1e12) == 30000);
	REQUIRE(mfd_presence_clamp_ttl_ms(NAN) == MFD_PRESENCE_TTL_DEFAULT_MS);
	REQUIRE(mfd_presence_clamp_ttl_ms(INFINITY) == MFD_PRESENCE_TTL_DEFAULT_MS);
	in = request("streamdeck", "1", true, 100.0);
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_OK && req.ttl_ms == 3000);
	in = request("streamdeck", "1", true, 600000.0);
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_OK && req.ttl_ms == 30000);

	/* a long version is cut to fit, never inside a UTF-8 character */
	char long_version[80];
	memset(long_version, 'x', sizeof(long_version));
	long_version[sizeof(long_version) - 1] = '\0';
	in = request("streamdeck", long_version, false, 0.0);
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_OK);
	REQUIRE(strlen(req.version) == MFD_PRESENCE_VERSION_MAX - 1);
	char accented[64];
	memset(accented, 'a', 30);
	memcpy(accented + 30, "\xC3\xA9\xC3\xA9", 4); /* "éé": the 31st byte would end inside the first é */
	accented[34] = '\0';
	in = request("streamdeck", accented, false, 0.0);
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_OK);
	REQUIRE(strlen(req.version) == 30);

	REQUIRE(strcmp(mfd_presence_app_id(MFD_PRESENCE_STREAMDECK), "streamdeck") == 0);
	REQUIRE(strcmp(mfd_presence_app_id(MFD_PRESENCE_OPENDECK), "opendeck") == 0);
	REQUIRE(strcmp(mfd_presence_app_id(MFD_PRESENCE_COMPANION), "companion") == 0);
	REQUIRE(strcmp(mfd_presence_app_id(MFD_PRESENCE_APP_COUNT), "") == 0);
	return 0;
}

static int test_ttl(void)
{
	struct mfd_presence p;
	struct mfd_presence_request sd;
	struct mfd_presence_request comp;
	struct mfd_presence_request_in in;
	mfd_presence_init(&p);
	in = request("streamdeck", "1.5.1", true, 10000.0);
	REQUIRE(mfd_presence_validate(&in, &sd) == MFD_PRESENCE_OK);
	in = request("companion", "1.5.1", true, 4000.0);
	REQUIRE(mfd_presence_validate(&in, &comp) == MFD_PRESENCE_OK);

	const uint64_t t0 = MS(1000000); /* the clock does not start at 0 */
	/* nobody until the first hello */
	REQUIRE(mfd_presence_mask(&p, t0) == 0U);
	REQUIRE(!mfd_presence_is_present(&p, MFD_PRESENCE_STREAMDECK, t0));

	/* the first hello: present at once, and "just appeared" */
	REQUIRE(mfd_presence_note(&p, &sd, t0));
	REQUIRE(mfd_presence_is_present(&p, MFD_PRESENCE_STREAMDECK, t0));
	REQUIRE(mfd_presence_mask(&p, t0) == (1U << MFD_PRESENCE_STREAMDECK));
	/* until the TTL has passed, not one nanosecond longer */
	REQUIRE(mfd_presence_is_present(&p, MFD_PRESENCE_STREAMDECK, t0 + MS(9999)));
	REQUIRE(!mfd_presence_is_present(&p, MFD_PRESENCE_STREAMDECK, t0 + MS(10000)));
	REQUIRE(mfd_presence_mask(&p, t0 + MS(10001)) == 0U);

	/* a sender repeating every ttlMs / 2 never drops out, and a repeat is not "just appeared" */
	REQUIRE(mfd_presence_note(&p, &sd, t0 + MS(20000))); /* back after the expiry: appeared again */
	for (int k = 1; k <= 10; ++k) {
		const uint64_t at = t0 + MS(20000) + MS(5000) * (uint64_t)k;
		REQUIRE(mfd_presence_is_present(&p, MFD_PRESENCE_STREAMDECK, at - 1U));
		REQUIRE(!mfd_presence_note(&p, &sd, at));
	}
	const uint64_t last = t0 + MS(20000) + MS(50000);

	/* two apps, each with its own TTL */
	REQUIRE(mfd_presence_note(&p, &comp, last));
	REQUIRE(mfd_presence_mask(&p, last + MS(3999)) ==
		((1U << MFD_PRESENCE_STREAMDECK) | (1U << MFD_PRESENCE_COMPANION)));
	REQUIRE(mfd_presence_mask(&p, last + MS(4000)) == (1U << MFD_PRESENCE_STREAMDECK));
	REQUIRE(mfd_presence_mask(&p, last + MS(10000)) == 0U);

	/* a later hello with a shorter TTL shortens it; the version follows the latest hello */
	struct mfd_presence_request quick;
	in = request("streamdeck", "1.6.0", true, 3000.0);
	REQUIRE(mfd_presence_validate(&in, &quick) == MFD_PRESENCE_OK);
	const uint64_t t1 = last + MS(60000);
	REQUIRE(mfd_presence_note(&p, &quick, t1));
	REQUIRE(strcmp(p.apps[MFD_PRESENCE_STREAMDECK].version, "1.6.0") == 0);
	REQUIRE(mfd_presence_is_present(&p, MFD_PRESENCE_STREAMDECK, t1 + MS(2999)));
	REQUIRE(!mfd_presence_is_present(&p, MFD_PRESENCE_STREAMDECK, t1 + MS(3000)));

	/* a clock read just before the hello was stored (another thread) still counts it as present */
	REQUIRE(mfd_presence_is_present(&p, MFD_PRESENCE_STREAMDECK, t1 - 1U));

	/* bad input does nothing */
	REQUIRE(!mfd_presence_note(NULL, &sd, t1));
	REQUIRE(!mfd_presence_note(&p, NULL, t1));
	REQUIRE(!mfd_presence_is_present(NULL, MFD_PRESENCE_STREAMDECK, t1));
	REQUIRE(!mfd_presence_is_present(&p, MFD_PRESENCE_APP_COUNT, t1));
	REQUIRE(mfd_presence_mask(NULL, t1) == 0U);
	return 0;
}

static int test_help_url(void)
{
	char url[256];
	REQUIRE(strcmp(mfd_help_lang("en-US"), "en") == 0);
	REQUIRE(strcmp(mfd_help_lang("en-GB"), "en") == 0);
	REQUIRE(strcmp(mfd_help_lang(""), "en") == 0);
	REQUIRE(strcmp(mfd_help_lang(NULL), "en") == 0);
	REQUIRE(strcmp(mfd_help_lang("de-DE"), "de") == 0);
	REQUIRE(strcmp(mfd_help_lang("es-ES"), "es") == 0);
	REQUIRE(strcmp(mfd_help_lang("es-MX"), "es") == 0);
	REQUIRE(strcmp(mfd_help_lang("fr-FR"), "fr") == 0);
	REQUIRE(strcmp(mfd_help_lang("it-IT"), "it") == 0);
	REQUIRE(strcmp(mfd_help_lang("ja-JP"), "ja") == 0);
	REQUIRE(strcmp(mfd_help_lang("ko-KR"), "ko") == 0);
	REQUIRE(strcmp(mfd_help_lang("nl-NL"), "nl") == 0);
	REQUIRE(strcmp(mfd_help_lang("pt-BR"), "pt-BR") == 0);
	REQUIRE(strcmp(mfd_help_lang("pt-PT"), "pt-BR") == 0);
	REQUIRE(strcmp(mfd_help_lang("ru-RU"), "ru") == 0);
	REQUIRE(strcmp(mfd_help_lang("tr-TR"), "tr") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-CN"), "zh-CN") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-TW"), "zh-TW") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-HK"), "zh-TW") == 0);
	REQUIRE(strcmp(mfd_help_lang("pl-PL"), "en") == 0); /* not one of the thirteen: English */
	REQUIRE(strcmp(mfd_help_lang("deu"), "en") == 0);   /* "de" must be the whole language part */
	mfd_help_desk_url("ja-JP", url, sizeof(url));
	REQUIRE(strcmp(url, "https://jbrick2070.github.io/streamdeck-fadester/help/ja/fadester-desk.html") == 0);
	mfd_help_desk_url("en-US", url, sizeof(url));
	REQUIRE(strcmp(url, "https://jbrick2070.github.io/streamdeck-fadester/help/en/fadester-desk.html") == 0);
	/* the help home's Fadester Desk page is not online yet: the dock opens its own guide until it is */
	REQUIRE(!mfd_help_desk_web_live());
	return 0;
}

int main(void)
{
	REQUIRE(test_validation() == 0);
	REQUIRE(test_ttl() == 0);
	REQUIRE(test_help_url() == 0);
	printf("test-presence: ok\n");
	return 0;
}

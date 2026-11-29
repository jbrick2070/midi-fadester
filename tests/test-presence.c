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
	REQUIRE(req.app == MFD_PRESENCE_STREAMDECK && req.ttl_ms == 10000);
	in = request("opendeck", "2.0", false, 0.0);
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_OK && req.app == MFD_PRESENCE_OPENDECK);
	REQUIRE(req.ttl_ms == MFD_PRESENCE_TTL_DEFAULT_MS); /* left out: the default */
	in = request("companion", NULL, false, 0.0);
	REQUIRE(mfd_presence_validate(&in, &req) == MFD_PRESENCE_OK &&
		req.app == MFD_PRESENCE_COMPANION); /* optional */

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

	/* a later hello with a shorter TTL shortens it */
	struct mfd_presence_request quick;
	in = request("streamdeck", "1.6.0", true, 3000.0);
	REQUIRE(mfd_presence_validate(&in, &quick) == MFD_PRESENCE_OK);
	const uint64_t t1 = last + MS(60000);
	REQUIRE(mfd_presence_note(&p, &quick, t1));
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
	REQUIRE(strcmp(mfd_help_lang("pl-PL"), "en") == 0);    /* not one of the thirteen: English */
	REQUIRE(strcmp(mfd_help_lang("deu"), "en") == 0);      /* "de" must be the whole language part */
	REQUIRE(strcmp(mfd_help_lang("pt_BR"), "pt-BR") == 0); /* "_" as some systems spell it */
	REQUIRE(strcmp(mfd_help_lang("zh_CN"), "zh-CN") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh_TW"), "zh-TW") == 0);
	REQUIRE(strcmp(mfd_help_lang("de_DE"), "de") == 0);
	REQUIRE(strcmp(mfd_help_lang("pt-br"), "pt-BR") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-tw"), "zh-TW") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh"), "zh-CN") == 0);
	REQUIRE(strcmp(mfd_help_lang("uk-UA"), "en") == 0);
	REQUIRE(strcmp(mfd_help_lang("kmr-TR"), "en") == 0); /* the country is not the language */
	/* Traditional Chinese by a whole region or script subtag, never by part of one */
	REQUIRE(strcmp(mfd_help_lang("zh-Hant"), "zh-TW") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh_Hant_TW"), "zh-TW") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-hk"), "zh-TW") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-MO"), "zh-TW") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-Hans-CN"), "zh-CN") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-SG"), "zh-CN") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-TWX"), "zh-CN") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-MOO"), "zh-CN") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-Hants"), "zh-CN") == 0);
	/* the script decides before the region (as the help home's own language pick does) */
	REQUIRE(strcmp(mfd_help_lang("zh-Hans-TW"), "zh-CN") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-Hans-HK"), "zh-CN") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-Hans-MO"), "zh-CN") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-Hant-CN"), "zh-TW") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh-HANS-tw"), "zh-CN") == 0);
	/* POSIX locales: the charset (".UTF-8") and the modifier ("@euro") are not part of the tag */
	REQUIRE(strcmp(mfd_help_lang("zh_TW.UTF-8"), "zh-TW") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh_HK.UTF-8"), "zh-TW") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh_CN.UTF-8"), "zh-CN") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh.UTF-8"), "zh-CN") == 0);
	REQUIRE(strcmp(mfd_help_lang("zh_CN.TW"), "zh-CN") == 0); /* "TW" after the "." is a charset, not a region */
	REQUIRE(strcmp(mfd_help_lang("de_DE.UTF-8"), "de") == 0);
	REQUIRE(strcmp(mfd_help_lang("de_DE@euro"), "de") == 0);
	REQUIRE(strcmp(mfd_help_lang("de.UTF-8"), "de") == 0);
	REQUIRE(strcmp(mfd_help_lang("de@euro"), "de") == 0);
	REQUIRE(strcmp(mfd_help_lang("pt_BR.UTF-8"), "pt-BR") == 0);
	REQUIRE(strcmp(mfd_help_lang("C.UTF-8"), "en") == 0);
	/* ASCII case folding, whatever the C library's locale (a Turkish one would not fold 'I' to 'i') */
	REQUIRE(strcmp(mfd_help_lang("IT-IT"), "it") == 0);
	REQUIRE(strcmp(mfd_help_lang("TR-TR"), "tr") == 0);
	REQUIRE(strcmp(mfd_help_lang("ZH-TW"), "zh-TW") == 0);

	/* The help home's Fadester Desk page is online for all thirteen languages: the live URL for each of Midi
	 * Fadester's (and OBS's) locale names, data/locale/<name>.ini */
	static const char *const k_live[][2] = {
		{"en-US", "en"}, {"de-DE", "de"},    {"es-ES", "es"},    {"fr-FR", "fr"},    {"it-IT", "it"},
		{"ja-JP", "ja"}, {"ko-KR", "ko"},    {"nl-NL", "nl"},    {"pt-BR", "pt-BR"}, {"ru-RU", "ru"},
		{"tr-TR", "tr"}, {"zh-CN", "zh-CN"}, {"zh-TW", "zh-TW"},
	};
	for (size_t i = 0U; i < sizeof(k_live) / sizeof(k_live[0]); ++i) {
		char want[256];
		snprintf(want, sizeof(want),
			 "https://jbrick2070.github.io/streamdeck-fadester/help/%s/fadester-desk.html", k_live[i][1]);
		strcpy(url, "stale"); /* each call must write the URL, not leave the last one */
		mfd_help_desk_url(k_live[i][0], url, sizeof(url));
		REQUIRE(strcmp(url, want) == 0);
	}
	/* any other language, and no locale at all: the English page */
	static const char *const k_english[] = {"pl-PL", "sv-SE", "uk-UA", "", NULL};
	for (size_t i = 0U; i < sizeof(k_english) / sizeof(k_english[0]); ++i) {
		strcpy(url, "stale");
		mfd_help_desk_url(k_english[i], url, sizeof(url));
		REQUIRE(strcmp(url, "https://jbrick2070.github.io/streamdeck-fadester/help/en/fadester-desk.html") ==
			0);
	}
	/* a buffer too small is cut, never overrun */
	char tiny[8];
	mfd_help_desk_url("ja-JP", tiny, sizeof(tiny));
	REQUIRE(strcmp(tiny, "https:/") == 0);
	char one[1] = {'x'};
	mfd_help_desk_url("ja-JP", one, sizeof(one)); /* room for the NUL only: the empty string */
	REQUIRE(one[0] == '\0');
	/* no buffer, or no room at all: nothing is written */
	mfd_help_desk_url("ja-JP", NULL, 16U);
	char keep = 'z';
	mfd_help_desk_url("ja-JP", &keep, 0U);
	REQUIRE(keep == 'z');
	/* the settings window's Help (Midi Fadester's own page) and its Fadester for OBS links (Stream Deck page) */
	mfd_help_page_url("de-DE", "midi", url, sizeof(url));
	REQUIRE(strcmp(url, "https://jbrick2070.github.io/streamdeck-fadester/help/de/midi.html") == 0);
	mfd_help_page_url("zh_TW.UTF-8", "stream-deck", url, sizeof(url));
	REQUIRE(strcmp(url, "https://jbrick2070.github.io/streamdeck-fadester/help/zh-TW/stream-deck.html") == 0);
	mfd_help_page_url(NULL, "midi", url, sizeof(url));
	REQUIRE(strcmp(url, "https://jbrick2070.github.io/streamdeck-fadester/help/en/midi.html") == 0);
	mfd_help_page_url("fr-FR", NULL, url, sizeof(url)); /* no page: the help home itself */
	REQUIRE(strcmp(url, "https://jbrick2070.github.io/streamdeck-fadester/help/fr/index.html") == 0);
	/* the page is live: the dock's "?" opens it (test-ui-dialog checks the URL and the fallback to the guide) */
	REQUIRE(mfd_help_desk_web_live());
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

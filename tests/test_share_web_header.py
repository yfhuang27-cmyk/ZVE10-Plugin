#!/usr/bin/env python3
"""Guards for the generated wireless-share page (include/zvp_share_web.h).

Covers issue #185: every -DZVP_LANG_* build must serve its own language, and each
build embeds only that single language (no English fallback dictionary and no
runtime language switcher). These checks need only a host C compiler, so they run
in CI even where Playwright is unavailable; tests/web/ui.test.mjs covers the
behaviour in a real browser.

    uv run python tests/test_share_web_header.py      # standalone
    uv run pytest tests/test_share_web_header.py      # or under pytest
"""
from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
I18N = os.path.join(ROOT, "web", "i18n")
DUMPER = os.path.join(ROOT, "tests", "web", "dump_share_page.c")

CJK = re.compile(r"[\u4e00-\u9fff]")
LANGS = ["zh", "tw", "en", "vi", "ja", "th", "id"]
# One string that must appear verbatim in the page served by that build.
SENTINEL = {
    "zh": "相册", "tw": "相簿", "en": "Gallery", "vi": "Thư viện",
    "ja": "アルバム", "th": "อัลบั้ม", "id": "Galeri",
}
HTML_LANG = {"zh": "zh-CN", "tw": "zh-TW", "en": "en",
             "vi": "vi", "ja": "ja", "th": "th", "id": "id"}

_pages: dict[tuple[str, bool], str] = {}


def _cc() -> str:
    return os.environ.get("CC") or "gcc"


def render(lang: str, auth: bool = False) -> str:
    """Compile the header for `lang` and return the page the camera would serve."""
    key = (lang, auth)
    if key in _pages:
        return _pages[key]
    tmp = tempfile.mkdtemp(prefix="zvp-web-")
    try:
        exe = os.path.join(tmp, "dump")
        cmd = [_cc(), "-std=c11", "-Wall", "-Wextra", "-Werror",
               "-I", os.path.join(ROOT, "include")]
        if lang != "zh":
            cmd.append("-DZVP_LANG_%s=1" % lang.upper())
        if auth:
            cmd.append("-DZVP_DUMP_AUTH=1")
        cmd += [DUMPER, "-o", exe]
        subprocess.run(cmd, check=True, capture_output=True)
        out = subprocess.run([exe], check=True, capture_output=True).stdout.decode("utf-8")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    _pages[key] = out
    return out


def dicts_in(page: str) -> dict[str, str]:
    mark = "window.ZVP_I18N="
    idx = page.index(mark) + len(mark)
    val, _ = json.JSONDecoder().raw_decode(page, idx)
    assert isinstance(val, dict) and val, "the page no longer carries a window.ZVP_I18N dictionary"
    return val


def shell_without_dict(page: str) -> str:
    """The page around window.ZVP_I18N=..., for checking untranslated markup."""
    mark = "window.ZVP_I18N="
    idx = page.index(mark) + len(mark)
    _, end = json.JSONDecoder().raw_decode(page, idx)
    return page[:idx] + page[end:]


def load_dict(lang: str) -> dict[str, str]:
    with open(os.path.join(I18N, lang + ".json"), encoding="utf-8") as fh:
        return json.load(fh)


def test_generated_header_is_in_sync() -> None:
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "gen_share_web.py"), "--check"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr or r.stdout


def test_translation_files_agree_on_keys_and_placeholders() -> None:
    base = load_dict("en")
    ph = re.compile(r"\{[a-z]+\}")
    for lang in LANGS:
        d = load_dict(lang)
        assert set(d) == set(base), "%s.json key set differs from en.json" % lang
        for k, v in d.items():
            assert v.strip(), "%s.json: %s is empty" % (lang, k)
            assert sorted(ph.findall(v)) == sorted(ph.findall(base[k])), \
                "%s.json: %s has the wrong placeholders (%r)" % (lang, k, v)


def test_every_build_serves_its_own_language() -> None:
    for lang in LANGS:
        page = render(lang)
        assert ('<html lang="%s"' % HTML_LANG[lang]) in page, \
            "%s build does not set <html lang>" % lang
        assert SENTINEL[lang] in page, "%s build is missing its own strings" % lang


def test_every_build_embeds_only_its_own_dictionary() -> None:
    """Every firmware build embeds exactly one dictionary: its own language."""
    for lang in LANGS:
        page = render(lang)
        d = dicts_in(page)
        expected = load_dict(lang)
        assert d == expected, "%s build embedded the wrong dictionary" % lang
        for needle in ("#lang-sel", "ZVP_LANG_NAMES", "ZVP_DEFAULT_LANG",
                       "Z.setLang", "ZVP_SHARE_WEB_ALL_LANGS"):
            assert needle not in page, "%s build still carries %s" % (lang, needle)


def test_generated_header_has_no_multi_language_scaffolding() -> None:
    with open(os.path.join(ROOT, "include", "zvp_share_web.h"), encoding="utf-8") as fh:
        header = fh.read()
    for needle in ("ZVP_SHARE_WEB_ALL_LANGS", "ZVP_WEB_LANG_NAMES",
                   "ZVP_WEB_DICTS", "ZVP_WEB_ACTIVE_CODE"):
        assert needle not in header, "generated header still defines %s" % needle


def test_no_chinese_leaks_into_a_non_chinese_build() -> None:
    """The exact regression from issue #185.

    Japanese and Traditional Chinese share the CJK block with Simplified Chinese, so
    they are checked by sentinel only (same split as tests/test_zvp_locale_smoke.c).
    """
    for lang in ("en", "vi", "th", "id"):
        page = render(lang)
        d = dicts_in(page)
        for k, v in d.items():
            assert not CJK.search(v), "%s build: %s still Chinese: %r" % (lang, k, v)
        # Nothing outside the dictionary may carry Chinese either (markup, labels…).
        shell = shell_without_dict(page)
        hit = CJK.search(shell)
        assert not hit, "%s build has Chinese markup near: %r" % (
            lang, shell[max(0, hit.start() - 40):hit.start() + 40])


def test_auth_page_asks_for_six_digit_pin() -> None:
    for lang in LANGS:
        page = render(lang, auth=True)
        assert ('<html lang="%s"' % HTML_LANG[lang]) in page, \
            "%s auth page does not set <html lang>" % lang
        assert 'maxlength="6"' in page, "%s auth page PIN input is not 6 digits" % lang
        assert 'inputmode="numeric"' in page, "%s auth page lacks numeric inputmode" % lang
        assert "__T:" not in page and "__ZVP_" not in page, \
            "%s auth page still has unreplaced placeholders" % lang


def test_page_keeps_the_api_contract() -> None:
    page = render("vi")
    for route in ("/api/media", "/api/thumb", "/api/file", "/api/fs", "/api/scan",
                  "/api/config", "/api/apply_wifi", "/api/ftp_push", "/api/ftp_status",
                  "/api/myip", "/api/status"):
        assert route in page, "the page stopped calling %s" % route


def main() -> int:
    fns = [v for k, v in sorted(globals().items()) if k.startswith("test_")]
    for fn in fns:
        fn()
        print("  [OK] %s" % fn.__name__)
    print("[pass] share web header: %d checks" % len(fns))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

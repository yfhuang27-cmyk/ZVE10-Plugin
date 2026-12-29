#!/usr/bin/env python3
"""Generate include/zvp_share_web.h from the readable sources in web/.

The wireless-share page used to live as one hand-written Chinese C string, which is
why every language build served a Chinese page (issue #185).  The page now lives in
web/ as plain HTML/CSS/JS with every visible string in web/i18n/<lang>.json, and this
script bakes it back into the single C header the plugin embeds.

Language selection happens in the C preprocessor: the header defines one macro per
dictionary and only the one referenced by the active ZVP_LANG_* build ends up in the
binary.  Every firmware build embeds exactly one language (its own dictionary and PIN
page); there is no bilingual fallback and no runtime language switcher.

Usage:
    uv run python tools/gen_share_web.py            # rewrite the header
    uv run python tools/gen_share_web.py --check    # fail if it is stale
"""
from __future__ import annotations

import argparse
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WEB = os.path.join(ROOT, "web")
I18N = os.path.join(WEB, "i18n")
AUTH = os.path.join(WEB, "auth.html")
OUT = os.path.join(ROOT, "include", "zvp_share_web.h")

# Order matters: it fixes the order of the #if chain and of the generated macros.
LANGS = ["zh", "tw", "en", "vi", "ja", "th", "id"]
LANG_GUARD = {
    "zh": None,  # the fallback branch of the #if chain
    "tw": "ZVP_LANG_TW",
    "en": "ZVP_LANG_EN",
    "vi": "ZVP_LANG_VI",
    "ja": "ZVP_LANG_JA",
    "th": "ZVP_LANG_TH",
    "id": "ZVP_LANG_ID",
}
HTML_LANG = {
    "zh": "zh-CN", "tw": "zh-TW", "en": "en",
    "vi": "vi", "ja": "ja", "th": "th", "id": "id",
}
CSS_MARK = "/*__ZVP_CSS__*/"
JS_MARK = "/*__ZVP_JS__*/"
I18N_MARK = "/*__ZVP_I18N__*/"
HTML_LANG_MARK = "__ZVP_HTML_LANG__"
T_MARK = re.compile(r"__T:([A-Za-z0-9_.]+)__")


def read(path: str) -> str:
    with open(path, "r", encoding="utf-8") as fh:
        return fh.read()


def minify_css(src: str) -> str:
    src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    src = re.sub(r"\s*([{}:;,>])\s*", r"\1", src)
    src = re.sub(r";}", "}", src)
    src = re.sub(r"\s+", " ", src)
    return src.strip()


def minify_html(src: str) -> str:
    src = re.sub(r"<!--.*?-->", "", src, flags=re.S)
    # Collapse the whitespace that only exists for indentation between tags.
    src = re.sub(r">\s+<", "><", src)
    src = re.sub(r"\s*\n\s*", " ", src)
    return re.sub(r"\s{2,}", " ", src).strip()


def minify_js(src: str) -> str:
    """Conservative: drop comment-only lines and indentation, keep the newlines.

    Anything cleverer risks breaking on the `//` inside 'ftp://' or inside the URL
    regex, and the few hundred bytes of newlines are not worth that risk.
    """
    out = []
    in_block = False
    for raw in src.splitlines():
        line = raw.strip()
        if in_block:
            end = line.find("*/")
            if end < 0:
                continue
            in_block = False
            line = line[end + 2:].strip()
            if not line:
                continue
        if line.startswith("//"):
            continue
        if line.startswith("/*"):
            if "*/" in line:
                line = line.split("*/", 1)[1].strip()
                if not line:
                    continue
            else:
                in_block = True
                continue
        # Trailing block comment on an otherwise normal line (never contains a string).
        m = re.search(r"\s+/\*[^*/]*\*/\s*$", line)
        if m:
            line = line[: m.start()].rstrip()
        if not line:
            continue
        out.append(line)
    return "\n".join(out)


def c_atoms(text: str) -> list[str]:
    """Escape `text` into indivisible pieces: one per source character."""
    table = {"\\": "\\\\", '"': '\\"', "\n": "\\n", "\t": "\\t",
             # Defuse trigraphs ("??(" and friends) without touching the rendered text.
             "?": "\\?"}
    return [table.get(ch, ch) for ch in text if ch != "\r"]


def c_escape(text: str) -> str:
    return "".join(c_atoms(text))


def c_chunks(text: str, width: int = 150) -> list[str]:
    """Split escaped text into C string literals, never inside an escape sequence."""
    chunks: list[str] = []
    cur: list[str] = []
    size = 0
    for atom in c_atoms(text):
        cur.append(atom)
        size += len(atom)
        if size >= width:
            chunks.append("".join(cur))
            cur = []
            size = 0
    if cur:
        chunks.append("".join(cur))
    return chunks or [""]


def emit_literal(text: str, indent: str = "    ") -> str:
    return "\n".join('%s"%s"' % (indent, c) for c in c_chunks(text))


def html_escape(text: str) -> str:
    return (text.replace("&", "&amp;").replace("<", "&lt;")
                .replace(">", "&gt;").replace('"', "&quot;"))


def auth_page(lang: str, d: dict[str, str], shell: str) -> str:
    """Fill the PIN page for one language.

    This page is served before the share cookie exists, so it carries no script
    and no runtime dictionary: the build language is substituted here and the
    #if chain picks the one copy that ships.
    """
    def sub(m: "re.Match[str]") -> str:
        key = m.group(1)
        if key not in d:
            raise SystemExit("web/auth.html wants a key no dictionary has: %s" % key)
        return html_escape(d[key])

    out = T_MARK.sub(sub, shell).replace(HTML_LANG_MARK, HTML_LANG[lang])
    left = T_MARK.search(out)
    if left:
        raise SystemExit("web/auth.html still holds %s" % left.group(0))
    return out


def load_dicts() -> dict[str, dict[str, str]]:
    dicts: dict[str, dict[str, str]] = {}
    for lang in LANGS:
        path = os.path.join(I18N, lang + ".json")
        with open(path, "r", encoding="utf-8") as fh:
            dicts[lang] = json.load(fh)
    base = set(dicts["en"])
    for lang, d in dicts.items():
        missing = sorted(base - set(d))
        extra = sorted(set(d) - base)
        if missing:
            raise SystemExit("web/i18n/%s.json is missing keys: %s" % (lang, ", ".join(missing)))
        if extra:
            raise SystemExit("web/i18n/%s.json has unknown keys: %s" % (lang, ", ".join(extra)))
    return dicts


def dict_json(d: dict[str, str]) -> str:
    """One `{...}` dictionary, keys sorted so the output is reproducible."""
    return json.dumps({k: d[k] for k in sorted(d)}, ensure_ascii=False, separators=(",", ":"))


def build_header() -> str:
    html = read(os.path.join(WEB, "index.html"))
    css = minify_css(read(os.path.join(WEB, "app.css")))
    js = minify_js(read(os.path.join(WEB, "app.js")))
    auth = minify_html(read(AUTH))
    dicts = load_dicts()

    if HTML_LANG_MARK not in auth:
        raise SystemExit("web/auth.html lost its %s placeholder" % HTML_LANG_MARK)

    for mark in (CSS_MARK, JS_MARK, I18N_MARK, HTML_LANG_MARK):
        if mark not in html:
            raise SystemExit("web/index.html lost its %s placeholder" % mark)

    # Minify the shell first: the JS keeps its own newlines, and collapsing them into
    # spaces afterwards would hand automatic semicolon insertion a chance to bite.
    html = minify_html(html).replace(CSS_MARK, css).replace(JS_MARK, js)
    head, _, tail = html.partition(I18N_MARK)
    lang_head, _, lang_tail = head.partition(HTML_LANG_MARK)

    L: list[str] = []
    w = L.append
    w("#ifndef ZVP_SHARE_WEB_H")
    w("#define ZVP_SHARE_WEB_H")
    w("")
    w("/* AUTO-GENERATED by tools/gen_share_web.py from web/. Do not edit by hand:")
    w(" * change web/index.html, web/app.css, web/app.js or web/i18n/<lang>.json and")
    w(' * re-run `uv run python tools/gen_share_web.py`. */')
    w("")
    w('#include "zvp_i18n.h"')
    w("")
    w("/* One dictionary per UI language. Only the active macro below is")
    w(" * referenced, so the other six cost nothing in the .so. */")
    for lang in LANGS:
        w("#define ZVP_WEB_DICT_%s \\" % lang.upper())
        frag = emit_literal(dict_json(dicts[lang]), indent="    ")
        w(" \\\n".join(frag.splitlines()))
        w("")

    w("/* The PIN page, one copy per language. Only the copy the #if chain below")
    w(" * selects is referenced, so the other six cost nothing in the .so. */")
    for lang in LANGS:
        w("#define ZVP_WEB_AUTH_%s \\" % lang.upper())
        frag = emit_literal(auth_page(lang, dicts[lang], auth), indent="    ")
        w(" \\\n".join(frag.splitlines()))
        w("")

    w("/* Build language -> active dictionary and <html lang>. */")
    first = True
    for lang in LANGS:
        guard = LANG_GUARD[lang]
        if guard is None:
            continue
        w("%s defined(%s)" % ("#if" if first else "#elif", guard))
        w('#  define ZVP_WEB_ACTIVE_HTML_LANG "%s"' % HTML_LANG[lang])
        w("#  define ZVP_WEB_ACTIVE_DICT ZVP_WEB_DICT_%s" % lang.upper())
        w("#  define ZVP_WEB_AUTH_ACTIVE ZVP_WEB_AUTH_%s" % lang.upper())
        first = False
    w("#else")
    w('#  define ZVP_WEB_ACTIVE_HTML_LANG "%s"' % HTML_LANG["zh"])
    w("#  define ZVP_WEB_ACTIVE_DICT ZVP_WEB_DICT_ZH")
    w("#  define ZVP_WEB_AUTH_ACTIVE ZVP_WEB_AUTH_ZH")
    w("#endif")
    w("")
    w("static const char g_zvp_share_index_html[] =")
    w(emit_literal(lang_head))
    w("    ZVP_WEB_ACTIVE_HTML_LANG")
    w(emit_literal(lang_tail))
    w('    "window.ZVP_I18N=" ZVP_WEB_ACTIVE_DICT ";"')
    w(emit_literal(tail))
    w("    ;")
    w("")
    w("static const char g_zvp_share_auth_html[] = ZVP_WEB_AUTH_ACTIVE;")
    w("")
    w("#endif /* ZVP_SHARE_WEB_H */")
    return "\n".join(L) + "\n"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true",
                    help="exit non-zero when include/zvp_share_web.h is out of date")
    args = ap.parse_args()

    text = build_header()
    if args.check:
        cur = read(OUT) if os.path.exists(OUT) else ""
        if cur != text:
            sys.stderr.write(
                "include/zvp_share_web.h is stale; run: uv run python tools/gen_share_web.py\n")
            return 1
        print("include/zvp_share_web.h is up to date (%d bytes)" % len(text))
        return 0

    with open(OUT, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)
    print("wrote %s (%d bytes)" % (os.path.relpath(OUT, ROOT), len(text)))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

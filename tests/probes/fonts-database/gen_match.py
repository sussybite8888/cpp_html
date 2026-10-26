#!/usr/bin/env python3
"""Generates the fonts-database probe pages (tests/probes/fonts-database/*.html) and their sidecar *.cases.json.

A page is a list of `<div style="...">text</div>` children of <body>; `<name>.cases.json` lists, in the same order,
{"text": ..., "lang": ...} (the layout dump does not carry text or lang). After capture, compact_json.py rewrites the
Chrome JSON on one line (identical content) to keep the checked-in line count small. The Chrome side is produced by

  node tools/chrome/chrome_ref.mjs tests/probes/fonts-database/<name>.html --layout tests/probes/fonts-database/<name>.ref.json \
       --fonts --style-props font-family,font-size,font-weight,font-style

and compared by src/fonts/test/database_test.cpp. Families come from system_profiler SPFontsDataType (passed as a JSON
file with --profiler) so the pages cover every installed family without hard-coding the machine's list.
"""
import argparse, html, json, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))

LATIN = 'Hamburgefonstiv 0123'

# One sample string per script / block family: the probe for system fallback and per-script defaults.
SCRIPT_TEXT = {
    'cjk-han': '中文字体漢字語', 'hiragana': 'ひらがなカタカナ', 'hangul': '한국어글꼴', 'arabic': 'العربية فارسی اردو',
    'hebrew': 'עברית שלום', 'devanagari': 'हिन्दी देवनागरी', 'bengali': 'বাংলা ভাষা', 'tamil': 'தமிழ் எழுத்து',
    'telugu': 'తెలుగు భాష', 'kannada': 'ಕನ್ನಡ ಭಾಷೆ', 'malayalam': 'മലയാളം ഭാഷ', 'gujarati': 'ગુજરાતી ભાષા',
    'gurmukhi': 'ਪੰਜਾਬੀ ਭਾਸ਼ਾ', 'sinhala': 'සිංහල භාෂාව', 'thai': 'ภาษาไทย ตัวอักษร', 'lao': 'ພາສາລາວ',
    'khmer': 'ភាសាខ្មែរ', 'myanmar': 'မြန်မာဘာသာ', 'tibetan': 'བོད་སྐད་', 'armenian': 'Հայերեն լեզու',
    'georgian': 'ქართული ენა', 'ethiopic': 'አማርኛ ቋንቋ', 'cherokee': 'ᏣᎳᎩ', 'greek': 'Ελληνικά γλώσσα',
    'cyrillic': 'Русский язык', 'syriac': 'ܣܘܪܝܝܐ', 'thaana': 'ދިވެހި', 'mongolian': 'ᠮᠣᠩᠭᠣᠯ', 'nko': 'ߒߞߏ',
    'tifinagh': 'ⴰⵎⴰⵣⵉⵖ', 'canadian': 'ᓀᐦᐃᔭᐍᐏᐣ', 'runic': 'ᚠᚢᚦᚨᚱᚲ', 'ogham': 'ᚁᚂᚃᚄ', 'math': '∑∫√∞≠≤ ℝℂ𝔸',
    'arrows': '←↑→↓⇒⇔', 'dingbats': '✓✔✘❤★☆', 'misc-symbols': '☀☁☂☃♠♣♥♦', 'box-drawing': '─│┌┐└┘▀▄█',
    'braille': '⠁⠃⠉⠙', 'currency': '€£¥₹₽₩₪', 'emoji': '😀😎🎉🚀🇯🇵👨‍👩‍👧', 'emoji-text': '☺︎✈︎❤︎', 'emoji-vs16': '☺️✈️❤️',
    'cjk-punct': '、。「」『』〜', 'fullwidth': 'ＡＢＣ１２３', 'latin-ext': 'ĀāĂăŁłŐőŸ', 'ipa': 'ɐɑɒɓɔɕɖ',
    'combining': 'é ä ñ', 'pua': '', 'musical': '𝄞𝄢♩♪', 'ancient': '𐎀𐎁𐎂 𓀀𓀁', 'gothic': '𐌰𐌱𐌲',
    'cuneiform': '𒀀𒀁𒀂', 'coptic': 'ⲀⲂⲄ', 'glagolitic': 'ⰀⰁⰂ', 'vai': 'ꕙꔤ', 'javanese': 'ꦗꦮ', 'balinese': 'ᬩᬮᬶ',
    'sundanese': 'ᮘᮞ', 'lepcha': 'ᰛᰩ', 'ol-chiki': 'ᱚᱞ', 'phags-pa': 'ꡀꡁ', 'yi': 'ꀀꀁꀂ', 'lisu': 'ꓐꓑ',
}

WEIGHTS = [100, 200, 300, 400, 500, 600, 700, 800, 900]


def esc(t):
    return html.escape(t, quote=True).replace('\n', ' ')


def quoted(f):
    return '"%s"' % f.replace('"', '\\"') if (' ' in f or not f.replace('-', '').isalnum()) else f


class Page:
    def __init__(self, name):
        self.name, self.divs, self.cases = name, [], []

    def add(self, style, text, lang=''):
        self.divs.append((style, text, lang))

    def write(self):
        # Single physical line each (the line budget counts lines, and nothing here is meant to be read by eye); the
        # divs are adjacent so no whitespace text nodes appear between the blocks of the `white-space: pre` body.
        with open(os.path.join(HERE, self.name + '.html'), 'w', encoding='utf-8') as f:
            f.write('<!doctype html><meta charset="utf-8"><title>%s</title><body style="margin:0;white-space:pre">' % self.name)
            for style, text, lang in self.divs:
                f.write('<div%s style="%s">%s</div>' % (' lang="%s"' % lang if lang else '', esc(style), esc(text)))
            f.write('\n')
        with open(os.path.join(HERE, self.name + '.cases.json'), 'w', encoding='utf-8') as f:
            f.write(json.dumps([{'text': text, 'lang': lang} for style, text, lang in self.divs], ensure_ascii=False, separators=(',', ':')) + '\n')


def families(profiler):
    d = json.load(open(profiler))['SPFontsDataType']
    fams = {}
    for f in d:
        for t in f['typefaces']:
            fams.setdefault(t['family'], []).append(t)
    return fams


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--profiler', required=True)
    a = ap.parse_args()
    fams = families(a.profiler)
    named = sorted(f for f in fams if not f.startswith('.'))
    named += ['Times', 'Courier', 'Helvetica', 'Arial', 'Georgia']
    named = sorted(set(named))

    # 1. Weight x style for every installed family (Blink-mac AppKit weight distance + italic trait).
    for chunk in range(0, len(named), 64):
        p = Page('match-weights-%02d' % (chunk // 64))
        for fam in named[chunk:chunk + 64]:
            for style in ('normal', 'italic', 'oblique'):
                for w in WEIGHTS:
                    p.add('font:%s %d 16px %s' % (style, w, quoted(fam)), LATIN)
        p.write()

    # 2. Intermediate weights and extremes on families with many faces.
    p = Page('match-weights-odd')
    for fam in ('Helvetica Neue', 'Avenir', 'Avenir Next', 'Menlo', 'Times', 'Helvetica', 'Courier', 'Georgia', 'Optima',
                'Gill Sans', 'Futura', 'Palatino', 'Hiragino Sans', 'PingFang SC', 'STIX Two Text', 'Arial', 'Charter', 'Baskerville'):
        for w in (1, 50, 150, 250, 350, 450, 550, 650, 750, 850, 950, 1000):
            for style in ('normal', 'italic'):
                p.add('font:%s %d 16px %s' % (style, w, quoted(fam)), LATIN)
    p.write()

    # 2b. system-ui (SF, the variable SFNS file's named instances) at every weight and style, and text sizes.
    p = Page('match-system-ui')
    for style in ('normal', 'italic', 'oblique'):
        for w in (1, 100, 150, 200, 250, 300, 350, 400, 450, 500, 550, 600, 650, 700, 750, 800, 850, 900, 950, 1000):
            p.add('font:%s %d 16px system-ui' % (style, w), LATIN)
    for lang in ('', 'ja', 'zh-CN', 'ko', 'ar', 'th', 'he', 'hi'):
        for w in (400, 700):
            p.add('font:%d 16px system-ui' % w, LATIN + ' ' + SCRIPT_TEXT['cjk-han'] + ' ' + SCRIPT_TEXT['arabic'] + ' ' + SCRIPT_TEXT['thai'], lang)
    p.write()

    # 3. PostScript names, full names, legacy/typographic names, case variants, system UI names.
    p = Page('match-names')
    names = []
    for fam, faces in fams.items():
        if fam.startswith('.'):
            continue
        for t in faces:
            names.append(t['_name'])
            names.append(t.get('fullname', ''))
            names.append(fam + ' ' + t.get('style', ''))
    names += ['HELVETICA', 'helvetica neue', 'hElVeTiCa NeUe', 'menlo', 'TIMES', 'times new roman', 'Arial Bold', 'Arial-BoldMT',
              'ArialMT', 'Helvetica-Bold', 'HelveticaNeue', 'HelveticaNeue-Light', 'Helvetica Neue Light', 'Helvetica Neue Medium',
              '.SF NS', '.SFNS-Regular', '.AppleSystemUIFont', '-apple-system', 'BlinkMacSystemFont', 'system-ui', 'SF Pro',
              'SF Pro Text', 'SF Pro Display', 'SFProText-Regular', 'SF Mono', 'SFMono-Regular', 'New York', 'NewYork-Regular',
              'San Francisco', '.SF NS Mono', '.SF NS Rounded', '.New York', 'LastResort', 'Apple Color Emoji', 'AppleColorEmoji',
              'Noto Sans', 'Roboto', 'Segoe UI', 'Calibri', 'Cambria', 'Consolas', 'Liberation Sans', 'DejaVu Sans', 'NoSuchFontXYZ',
              'ヒラギノ角ゴシック', 'ヒラギノ角ゴ ProN', 'Hiragino Kaku Gothic ProN', 'Hiragino Kaku Gothic Pro', '游ゴシック', 'Yu Gothic',
              'PingFang', '苹方-简', '蘋方-繁', '宋体', 'SimSun', 'Microsoft YaHei', '微软雅黑', 'STHeiti', '华文黑体', 'Heiti SC', '黑体-简',
              'Songti SC', '宋体-简', 'Kaiti SC', 'STKaiti', 'Apple SD Gothic Neo', '애플 SD 산돌고딕 Neo', 'AppleGothic', 'Malgun Gothic']
    seen = set()
    for n in names:
        if not n or n in seen:
            continue
        seen.add(n)
        for style in ('normal', 'italic'):
            for w in (400, 700):
                p.add('font:%s %d 16px %s' % (style, w, quoted(n)), LATIN)
    p.write()

    # 4. Generic families x locale (per-script defaults) with Latin and script text.
    generics = ['serif', 'sans-serif', 'monospace', 'cursive', 'fantasy', 'system-ui', 'ui-sans-serif', 'ui-serif',
                'ui-monospace', 'ui-rounded', 'math', 'emoji', 'fangsong', '-webkit-body', '-apple-system', 'BlinkMacSystemFont',
                '-webkit-standard', 'initial']
    langs = {'': LATIN, 'en': LATIN, 'ja': 'あア日本語 Latin', 'zh-CN': '中文汉字 Latin', 'zh-Hans': '中文汉字 Latin',
             'zh-TW': '中文漢字 Latin', 'zh-Hant': '中文漢字 Latin', 'zh-HK': '中文漢字 Latin', 'ko': '한국어 Latin', 'ar': 'العربية Latin',
             'he': 'עברית Latin', 'th': 'ภาษาไทย Latin', 'hi': 'हिन्दी Latin', 'ru': 'Русский Latin', 'el': 'Ελληνικά Latin',
             'bn': 'বাংলা Latin', 'ta': 'தமிழ் Latin', 'fa': 'فارسی Latin', 'hy': 'Հայերեն Latin', 'ka': 'ქართული Latin',
             'vi': 'Tiếng Việt Latin', 'tr': 'İstanbul Latin', 'de': 'Größe Latin', 'fr': 'Français Latin', 'x-unknown': LATIN}
    p = Page('generics')
    for g in generics:
        for lang, text in langs.items():
            for w in (400, 700):
                p.add('font:%d 16px %s' % (w, 'initial' if g == 'initial' else g) if g != 'initial' else 'font-weight:%d' % w, text, lang)
    # Fallback lists: unknown first family then a generic; and the lists the web actually uses.
    for stack in ('NoSuchFontXYZ', 'NoSuchFontXYZ, serif', 'NoSuchFontXYZ, sans-serif', 'NoSuchFontXYZ, monospace',
                  '-apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif', 'system-ui, sans-serif',
                  'Georgia, "Times New Roman", serif', '"SF Mono", Menlo, monospace', 'ui-monospace, SFMono-Regular, Menlo, monospace',
                  '"Helvetica Neue", Arial, sans-serif', 'Arial, sans-serif', 'Verdana, sans-serif', 'Tahoma, sans-serif',
                  '"Courier New", monospace', 'Consolas, Monaco, monospace', 'cursive', 'fantasy', 'Times New Roman'):
        for lang in ('', 'ja', 'zh-CN', 'ko'):
            p.add('font:400 16px %s' % stack, LATIN + ' ' + SCRIPT_TEXT['cjk-han'] if lang else LATIN, lang)
    p.write()

    # 5. Script text in default stacks (system fallback after the family list).
    p = Page('scripts')
    stacks = ['Helvetica', 'Times', 'Courier', 'Georgia, serif', 'Arial, sans-serif', 'Menlo, monospace', 'system-ui',
              '"Helvetica Neue", sans-serif', 'Avenir, sans-serif', 'serif', 'sans-serif', 'monospace']
    for key, text in SCRIPT_TEXT.items():
        for stack in stacks:
            p.add('font:400 16px %s' % stack, text)
    for key in ('cjk-han', 'hiragana', 'hangul', 'arabic', 'devanagari', 'thai', 'emoji', 'math', 'misc-symbols', 'hebrew', 'greek', 'cyrillic'):
        for w in (100, 300, 500, 700, 900):
            for style in ('normal', 'italic'):
                p.add('font:%s %d 16px Helvetica' % (style, w), SCRIPT_TEXT[key])
    for key in ('cjk-han', 'hiragana', 'hangul', 'emoji'):
        for lang in ('ja', 'zh-CN', 'zh-TW', 'zh-HK', 'ko', 'en'):
            for stack in ('Helvetica', 'system-ui', 'serif', 'monospace'):
                p.add('font:400 16px %s' % stack, SCRIPT_TEXT[key], lang)
    # Mixed-script runs and emoji sequences in one element.
    for text in ('Hello 世界 مرحبا Привет', 'ab 😀 cd', 'a‍b', 'ﬁ ﬂ ﬃ', '1️⃣ #️⃣', '👍🏽 👩🏿‍🚀', '🇺🇸🇯🇵', '©®™ ☎ ♿', '⁠x​x'):
        for stack in ('Helvetica', 'Times', 'system-ui'):
            p.add('font:400 16px %s' % stack, text)
    p.write()


if __name__ == '__main__':
    main()

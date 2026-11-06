names="decimal decimal-leading-zero arabic-indic armenian upper-armenian lower-armenian bengali cambodian khmer cjk-decimal devanagari georgian gujarati gurmukhi hebrew kannada lao malayalam mongolian myanmar oriya persian lower-roman upper-roman tamil telugu thai tibetan lower-alpha lower-latin upper-alpha upper-latin lower-greek hiragana hiragana-iroha katakana katakana-iroha disc circle square disclosure-open disclosure-closed cjk-earthly-branch cjk-heavenly-stem japanese-informal japanese-formal korean-hangul-formal korean-hanja-informal korean-hanja-formal simp-chinese-informal simp-chinese-formal trad-chinese-informal trad-chinese-formal cjk-ideographic ethiopic-numeric ethiopic-halehame ethiopic-halehame-am ethiopic-halehame-ti-er ethiopic-halehame-ti-et hangul hangul-consonant".split()
import random
random.seed(7)
vals=sorted(set(list(range(-5,70))+[99,100,101,110,111,119,120,199,200,201,1000,1001,1010,1011,1100,1110,1999,2000,3999,4000,9999,10000,10001,10010,10100,11000,19999,20000,20010,100000,100001,100010,100100,101000,110000,110010,999999,1000000,1000001,1001000,10000000,100000000,100000001,100010000,1000000000,2147483647,-10,-100,-9999,-10000,-99999999,-100000000,-2147483647,-2147483648]+[random.randint(-20000,200000) for _ in range(40)]))
h=['<!doctype html><meta charset=utf-8>']
for n in names:
  for v in vals:
    h.append(f'<ol start="{v}" style="list-style-type:{n}"><li id="{n}|{v}"></li></ol>')
open("counter_table.html","w").write('\n'.join(h))

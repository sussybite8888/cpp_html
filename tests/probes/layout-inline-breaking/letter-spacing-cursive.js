// What letter-spacing adds per script and in mixed text: nothing in the cursive scripts of CSS Text 3 (by script run, so
// also to the digits and punctuation of such a run), except to their spaces.
const scripts = {
  Latin:'abcde', Greek:'αβγδε', Cyrillic:'абвгд', Armenian:'աբգդե', Hebrew:'אבגדה', Arabic:'مرحبا', Syriac:'ܐܒܓܕܗ', Mandaic:'ࡀࡁࡂࡃࡄ', Nko:'ߊߋߌߍߎ',
  Mongolian:'ᠠᠡᠢᠣᠤ', PhagsPa:'ꡀꡁꡂꡃꡄ', HanifiRohingya:'\u{10D00}\u{10D01}\u{10D02}\u{10D03}\u{10D04}', Manichaean:'\u{10AC0}\u{10AC1}\u{10AC2}\u{10AC3}\u{10AC4}',
  PsalterPahlavi:'\u{10B80}\u{10B81}\u{10B82}\u{10B83}\u{10B84}', Sogdian:'\u{10F30}\u{10F31}\u{10F32}\u{10F33}\u{10F34}', OldSogdian:'\u{10F00}\u{10F01}\u{10F02}\u{10F03}\u{10F04}',
  OldUyghur:'\u{10F70}\u{10F71}\u{10F72}\u{10F73}\u{10F74}', Chorasmian:'\u{10FB0}\u{10FB1}\u{10FB2}\u{10FB3}\u{10FB4}', Adlam:'\u{1E900}\u{1E901}\u{1E902}\u{1E903}\u{1E904}', Elymaic:'\u{10FE0}\u{10FE1}\u{10FE2}\u{10FE3}\u{10FE4}',
  Devanagari:'कखगघङ', Bengali:'কখগঘঙ', Tamil:'கஙசஞட', Thai:'กขคงจ', Tibetan:'ཀཁགངཅ', Myanmar:'ကခဂဃင', Khmer:'កខគឃង', Georgian:'აბგდე', Hangul:'가나다라마', Han:'日本語文字', Hiragana:'あいうえお', Katakana:'アイウエオ', Ethiopic:'ሀለሐመሠ', Samaritan:'ࠀࠁࠂࠃࠄ', Nabataean:'\u{10880}\u{10881}\u{10882}\u{10883}\u{10884}',
  LatinInArabic:'مaم', ArabicInLatin:'aمb', SpaceInArabic:'م م', DigitInArabic:'م1م', ArabicDigits:'١٢٣', PunctInArabic:'م.م', ArabicComma:'م،م', NbspInArabic:'م م', Zwj:'م‍م', Zwnj:'م‌م', Mark:'مَم', Kashida:'مــم', Digits:'123', DigitsAfterArabic:'م123', ArabicThenLatin:'مرa', LatinThenArabic:'aمر', BracketsInArabic:'م(م)', ArabicSupplement:'ݐݑݒ', ArabicPresentation:'ﻡﺭﺡ', LatinSpace:'a b', LeadingDigit:'1م', LeadingBracket:'(م',
};
const out = {};
const host = document.createElement('div');
document.body.appendChild(host);
const measure = (text, css) => {
  const s = document.createElement('span');
  s.style.cssText = 'font:16px Helvetica;white-space:nowrap;' + css;
  s.textContent = text;
  host.appendChild(s);
  const w = s.getBoundingClientRect().width;
  s.remove();
  return w;
};
for (const [name, text] of Object.entries(scripts))
  out[name] = {text, added: +(measure(text, 'letter-spacing:2px') - measure(text, '')).toFixed(3)};
host.remove();
return out;

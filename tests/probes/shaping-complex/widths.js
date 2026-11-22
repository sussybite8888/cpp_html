// shaping-complex: canvas measureText widths in Chrome on macOS for complex scripts, in the system fonts the brief
// names (most of them morx fonts, shaped by shaping-aat) and in the OpenType fonts the complex shapers shape.
// Rows: family, size, text, width; the first row records the Chrome version.
const deva = ['हिन्दी', 'क्षत्रिय', 'र्क', 'कि', 'र्कि', 'द्ध', 'श्र', 'क्‍ष', 'क्‌ष', 'प्रेम', 'ट्रक', 'अर्थ', 'स्त्री', 'ि',
  'हिंदी', 'नमस्ते', 'ज्ञान', 'ऑफ़िस', 'र्य', 'ष्ट्र', 'देवनागरी लिपि'];
const beng = ['বাংলা', 'কোন', 'কৌ', 'ক্ষ', 'র্ক', 'শ্র', 'স্ত্রী', 'ক্য', 'র্য', 'ি', 'সংস্কৃত'];
const guru = ['ਪੰਜਾਬੀ', 'ਕ੍ਰ', 'ਸ੍ਵ', 'ਕਿ', 'ਖ਼', 'ਗੁਰਮੁਖੀ', 'ਪ੍ਰੀਤ', 'ਿ'];
const gujr = ['ગુજરાતી', 'ર્ક', 'ક્ષ', 'કિ', 'શ્ર', 'દ્ધ', 'ત્ર', 'ર્કિ'];
const orya = ['ଓଡ଼ିଆ', 'କ୍ଷ', 'ର୍କ', 'କୋ', 'କି', 'କୌ', 'ସ୍ତ୍ର', 'ି'];
const taml = ['தமிழ்', 'கொ', 'கோ', 'கௌ', 'க்ஷ', 'ஸ்ரீ', 'கி', 'ொ'];
const telu = ['తెలుగు', 'క్ష', 'ర్క', 'కొ', 'క్రి', 'స్త్రీ', 'కై', 'ి', 'శ్రీ'];
const knda = ['ಕನ್ನಡ', 'ರ್ಕ', 'ಕ್ಷ', 'ಕೊ', 'ಕ್ರಿ', 'ಸ್ತ್ರೀ', 'ಕೈ', 'ಿ', 'ರ್ಕೋ'];
const mlym = ['മലയാളം', 'ക്ഷ', 'കൊ', 'ന്റെ', 'ക്ക', 'കൗ', 'സ്ത്രീ', 'ി', 'ക്ര'];
const mymr = ['မြန်မာ', 'ကြ', 'င်္ဂ', 'မြို့', 'ကို', 'ေ', 'သွား', 'ကျွန်', 'ပြည်', 'ကြေး', 'ရှိ', 'ဗုဒ္ဓ'];
const khmr = ['ភាសាខ្មែរ', 'ស្រី', 'ក្រុម', 'កៅ', 'ើ', 'ព្រះ', 'ស្ត្រី', 'កើ', 'កោះ', 'ខ្ញុំ'];
const thai = ['ภาษาไทย', 'น้ำ', 'กำ', 'ปั้น', 'ญู', 'ฐุ', 'ป่ำ', 'ฝั่ง', 'ทั้งนี้', 'ำ'];
const laoo = ['ພາສາລາວ', 'ນ້ຳ', 'ກຳ', 'ຫຼ'];
const hang = ['한국어', '안녕하세요', 'ᄒᆞᆫ', 'ᄀᆞᆫ', 'ᄒᆡᆫ', '한〮', '〮', '각', '가'];
const hebr = ['שָׁלוֹם', 'בְּרֵאשִׁית', 'שׁ', 'וֹ', 'עִבְרִית', 'יִ', 'אַ', 'בּ', 'מַ֫ה'];
const arab = ['العربية', 'مرحبا', 'لا', 'الله', 'بِسْمِ', 'ـبـ', 'سلام', 'فارسی', 'ریاضی', 'هٔ', 'ك‍', 'ب‌ب',
  'لِلّٰهِ', 'مُحَمَّد', 'آ', '١٢٣'];
const syrc = ['ܫܠܡܐ', 'ܐܕܐ', 'ܡܐ', 'ܕܐ', 'ܒܝܬܐ'];
const tibt = ['བོད་ཡིག', 'སྐད', 'ཀྲུ', 'ཨོཾ', 'ཀཱི'];
const fonts = [
  ['Devanagari Sangam MN', deva], ['Kohinoor Devanagari', deva], ['ITF Devanagari', deva], ['Shree Devanagari 714', deva],
  ['Kohinoor Bangla', beng], ['Bangla Sangam MN', beng], ['Mukta Mahee', guru], ['Gurmukhi Sangam MN', guru],
  ['Kohinoor Gujarati', gujr], ['Gujarati Sangam MN', gujr], ['Noto Sans Oriya', orya], ['Oriya Sangam MN', orya],
  ['Tamil Sangam MN', taml], ['Kohinoor Telugu', telu], ['Telugu Sangam MN', telu], ['Noto Sans Kannada', knda],
  ['Kannada Sangam MN', knda], ['Malayalam Sangam MN', mlym], ['Myanmar Sangam MN', mymr], ['Myanmar MN', mymr],
  ['Noto Sans Myanmar', mymr], ['Khmer Sangam MN', khmr], ['Khmer MN', khmr], ['Thonburi', thai], ['Tahoma', thai],
  ['Sukhumvit Set', thai], ['Lao Sangam MN', laoo], ['Apple SD Gothic Neo', hang], ['AppleMyungjo', hang],
  ['Geeza Pro', arab], ['Arial', arab], ['Times New Roman', arab], ['Tahoma', arab], ['Noto Nastaliq Urdu', arab],
  ['Arial', hebr], ['Times New Roman', hebr], ['Noto Sans Syriac', syrc], ['Kailasa', tibt],
  ['Noto Serif Balinese', ['ᬩᬲᬩᬮᬶ', 'ᬓ᭄ᬱ', 'ᬓᬾ', 'ᬓᭀ', 'ᬶ']], ['Noto Sans Javanese', ['ꦗꦮ', 'ꦏ꧀ꦱ', 'ꦏꦺ', 'ꦺ', 'ꦲꦤꦕꦫꦏ']],
  ['Noto Sans Mongolian', ['ᠮᠣᠩᠭᠣᠯ', 'ᠠ᠋', 'ᠪᠢᠴᠢᠭ']], ['Noto Sans NKo', ['ߒߞߏ', 'ߊߞߊ', 'ߞߎ߲']],
];
const c = document.createElement('canvas').getContext('2d');
const out = ['chrome\t' + (navigator.userAgent.match(/Chrome\/[\d.]+/) || ['?'])[0]];
const quote = (f) => (f.includes(' ') ? '"' + f + '"' : f);
for (const [family, texts] of fonts) {
  for (const size of [16, 23]) {
    c.font = size + 'px ' + quote(family);
    for (const t of texts) out.push([family, size, t, c.measureText(t).width].join('\t'));
  }
}
return out.join('\n');

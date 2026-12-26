#include "ime.h"
#include "../../kernel/kernel.h"
#include <stdint.h>
#include <string.h>

struct ZhuyinEntry { uint32_t key, character; };
extern const struct ZhuyinEntry zy_table[], zy_end[];

struct ZhuyinReading { uint32_t key, character, cost; };
struct ZhuyinPhrase { uint64_t key; uint32_t offset, cost; };
extern const struct ZhuyinReading zy_readings[], zy_readings_end[];
extern const struct ZhuyinPhrase zy_phrases[], zy_phrases_end[];
extern const char zy_text[];

unsigned zhuyin_symbol(char key) {
  static const char layout[] = "1qaz2wsxedcrfv5tgbyhn8ik,9ol.0p;/-ujm";
  const char *location = key ? strchr(layout, key) : NULL;
  return location ? 0x3105 + (unsigned)(location - layout) : 0;
}
unsigned zhuyin_tone(char key) {
  return key == ' ' ? 1 : key == '6' ? 2 : key == '3' ? 3 : key == '4' ? 4 : key == '7' ? 5 : 0;
}
unsigned zhuyin_candidates(const char *keys, unsigned *out, unsigned capacity) {
  uint32_t reading = 0;
  unsigned tone = 1;
  for (; *keys; keys++) {
    unsigned symbol = zhuyin_symbol(*keys);
    if (!symbol) {
      tone = zhuyin_tone(*keys);
      if (!tone || keys[1]) return 0;
      break;
    }
    reading = reading * 38 + symbol - 0x3105 + 1;
  }
  size_t end = ((uintptr_t)zy_end - (uintptr_t)zy_table) / sizeof *zy_table;
  uint32_t target = reading * 6 + tone;
  size_t lower = 0, upper = end;
  while (lower < upper) {
    size_t mid = lower + (upper - lower) / 2;
    if (zy_table[mid].key < target) lower = mid + 1;
    else upper = mid;
  }
  unsigned count = 0;
  while (lower < end && zy_table[lower].key == target && count < capacity)
    out[count++] = zy_table[lower++].character;
  return count;
}

/* 音節索引從 1 開始，0 表示無法轉換或仍在輸入。 */
static unsigned smart_reading(uint32_t key) {
  size_t count = ((uintptr_t)zy_readings_end - (uintptr_t)zy_readings) / sizeof *zy_readings;
  size_t lo = 0, hi = count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (zy_readings[mid].key < key) lo = mid + 1;
    else hi = mid;
  }
  return lo < count && zy_readings[lo].key == key ? (unsigned)lo + 1 : 0;
}

static const struct ZhuyinPhrase *smart_phrase(uint64_t key) {
  size_t count = ((uintptr_t)zy_phrases_end - (uintptr_t)zy_phrases) / sizeof *zy_phrases;
  size_t lo = 0, hi = count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (zy_phrases[mid].key < key) lo = mid + 1;
    else hi = mid;
  }
  return lo < count && zy_phrases[lo].key == key ? &zy_phrases[lo] : NULL;
}

void zhuyin_sentence(const char *keys, char *out, size_t capacity, bool finalize) {
  zhuyin_render(keys,out,capacity,finalize,NULL);
}

static void emit_reading(const char *keys, const char *start, unsigned character,
                         char *out, size_t capacity, struct ZhuyinEdit *edit) {
  if (edit) {
    size_t pos = start - keys;
    edit->byte[pos] = strlen(out);
    if (edit->locked[pos]) character = edit->locked[pos];
  }
  if (character) append_unicode(out, capacity, character);
}

void zhuyin_render(const char *keys, char *out, size_t capacity, bool finalize, struct ZhuyinEdit *edit) {
  struct Syllable { const char *start, *end; unsigned id; } syllables[IME_CODE_MAX];
  unsigned count = 0;
  const char *p = keys;
  if (edit && (strlen(keys)>IME_CODE_MAX || edit->cursor>strlen(keys))) edit=NULL;
  const char *caret=edit ? keys+edit->cursor : NULL;
  while (*p && count < IME_CODE_MAX) {
    const char *start = p;
    uint32_t reading = 0;
    // 在句中插入注音時，尚未輸入聲調的讀音不能併入右側的字。
    while (*p && p - start < 3 && (p == start || p != caret)) {
      unsigned symbol = zhuyin_symbol(*p);
      if (!symbol) break;
      reading = reading * 38 + symbol - 0x3105 + 1;
      ++p;
    }
    unsigned tone = zhuyin_tone(*p);
    unsigned id = 0;
    if (reading && (tone || finalize || (*p && p != caret)))
      id = smart_reading(reading * 6 + (tone ? tone : 1));
    if (tone || p == start) ++p;
    syllables[count++] = (struct Syllable){start, p, id};
  }

  /* 從句尾找出總詞頻成本最低的分段，短詞和單字可共同組成整句。 */
  struct Choice { unsigned next; const char *phrase; uint32_t character; } chosen[IME_CODE_MAX];
  uint32_t cost[IME_CODE_MAX + 1];
  cost[count] = 0;
  for (unsigned i = count; i-- > 0;) {
    unsigned id = syllables[i].id;
    const struct ZhuyinReading *single = id ? &zy_readings[id - 1] : NULL;
    uint32_t character = single ? single->character : 0;
    chosen[i] = (struct Choice){i + 1, NULL, character};
    cost[i] = cost[i + 1] + (character ? single->cost : 512);
    uint64_t key = id;
    if (!key) continue;
    for (unsigned j = i + 1; j < count && j - i < 5 && syllables[j].id; ++j) {
      key = (key << 12) | syllables[j].id;
      const struct ZhuyinPhrase *phrase = smart_phrase(key);
      if (phrase && phrase->cost + cost[j + 1] <= cost[i]) {
        cost[i] = phrase->cost + cost[j + 1];
        chosen[i] = (struct Choice){j + 1, zy_text + phrase->offset, 0};
      }
    }
  }
  if (!capacity) return;
  out[0] = 0;
  for (unsigned i = 0; i < count; i = chosen[i].next) {
    if (chosen[i].phrase) {
      const char *text = chosen[i].phrase;
      for (unsigned j=i; j<chosen[i].next && *text; ++j)
        emit_reading(keys,syllables[j].start,next_unicode(&text),out,capacity,edit);
    } else if (chosen[i].character || (edit && edit->locked[syllables[i].start-keys])) {
      emit_reading(keys,syllables[i].start,chosen[i].character,out,capacity,edit);
    } else {
      if (edit) edit->byte[syllables[i].start-keys]=strlen(out);
      static const unsigned marks[] = {0, 0, 0x02ca, 0x02c7, 0x02cb, 0x02d9};
      for (p = syllables[i].start; p != syllables[i].end; ++p) {
        unsigned symbol = zhuyin_symbol(*p);
        if (!symbol) symbol = marks[zhuyin_tone(*p)];
        if (symbol) append_unicode(out, capacity, symbol);
      }
    }
  }
  if (edit) edit->byte[strlen(keys)]=strlen(out);
}

/* 平假名與片假名共用羅馬字表。常用的赫本式與訓令式拼法落在同一個假名。 */
struct Kana { const char *keys, *kana; };
static const struct Kana kana[] = {
  {"a","あ"}, {"i","い"}, {"u","う"}, {"e","え"}, {"o","お"},
  {"ka","か"}, {"ki","き"}, {"ku","く"}, {"ke","け"}, {"ko","こ"},
  {"sa","さ"}, {"si","し"}, {"shi","し"}, {"su","す"}, {"se","せ"}, {"so","そ"},
  {"ta","た"}, {"ti","ち"}, {"chi","ち"}, {"tu","つ"}, {"tsu","つ"}, {"te","て"}, {"to","と"},
  {"na","な"}, {"ni","に"}, {"nu","ぬ"}, {"ne","ね"}, {"no","の"},
  {"ha","は"}, {"hi","ひ"}, {"hu","ふ"}, {"fu","ふ"}, {"he","へ"}, {"ho","ほ"},
  {"ma","ま"}, {"mi","み"}, {"mu","む"}, {"me","め"}, {"mo","も"},
  {"ya","や"}, {"yu","ゆ"}, {"yo","よ"},
  {"ra","ら"}, {"ri","り"}, {"ru","る"}, {"re","れ"}, {"ro","ろ"},
  {"wa","わ"}, {"wi","うぃ"}, {"we","うぇ"}, {"wo","を"},
  {"ga","が"}, {"gi","ぎ"}, {"gu","ぐ"}, {"ge","げ"}, {"go","ご"},
  {"za","ざ"}, {"zi","じ"}, {"ji","じ"}, {"zu","ず"}, {"ze","ぜ"}, {"zo","ぞ"},
  {"da","だ"}, {"di","ぢ"}, {"du","づ"}, {"de","で"}, {"do","ど"},
  {"ba","ば"}, {"bi","び"}, {"bu","ぶ"}, {"be","べ"}, {"bo","ぼ"},
  {"pa","ぱ"}, {"pi","ぴ"}, {"pu","ぷ"}, {"pe","ぺ"}, {"po","ぽ"},
  {"kya","きゃ"}, {"kyu","きゅ"}, {"kyo","きょ"}, {"kye","きぇ"},
  {"gya","ぎゃ"}, {"gyu","ぎゅ"}, {"gyo","ぎょ"},
  {"sha","しゃ"}, {"shu","しゅ"}, {"sho","しょ"}, {"she","しぇ"},
  {"sya","しゃ"}, {"syu","しゅ"}, {"syo","しょ"},
  {"ja","じゃ"}, {"ju","じゅ"}, {"jo","じょ"}, {"je","じぇ"},
  {"jya","じゃ"}, {"jyu","じゅ"}, {"jyo","じょ"},
  {"zya","じゃ"}, {"zyu","じゅ"}, {"zyo","じょ"},
  {"cha","ちゃ"}, {"chu","ちゅ"}, {"cho","ちょ"}, {"che","ちぇ"},
  {"tya","ちゃ"}, {"tyu","ちゅ"}, {"tyo","ちょ"},
  {"cya","ちゃ"}, {"cyu","ちゅ"}, {"cyo","ちょ"},
  {"dya","ぢゃ"}, {"dyu","ぢゅ"}, {"dyo","ぢょ"},
  {"nya","にゃ"}, {"nyu","にゅ"}, {"nyo","にょ"},
  {"hya","ひゃ"}, {"hyu","ひゅ"}, {"hyo","ひょ"},
  {"bya","びゃ"}, {"byu","びゅ"}, {"byo","びょ"},
  {"pya","ぴゃ"}, {"pyu","ぴゅ"}, {"pyo","ぴょ"},
  {"mya","みゃ"}, {"myu","みゅ"}, {"myo","みょ"},
  {"rya","りゃ"}, {"ryu","りゅ"}, {"ryo","りょ"},
  {"fa","ふぁ"}, {"fi","ふぃ"}, {"fe","ふぇ"}, {"fo","ふぉ"}, {"fyu","ふゅ"},
  {"va","ゔぁ"}, {"vi","ゔぃ"}, {"vu","ゔ"}, {"ve","ゔぇ"}, {"vo","ゔぉ"},
  {"tsa","つぁ"}, {"tsi","つぃ"}, {"tse","つぇ"}, {"tso","つぉ"},
  {"thi","てぃ"}, {"dhi","でぃ"}, {"twu","とぅ"}, {"dwu","どぅ"},
  {"xa","ぁ"}, {"xi","ぃ"}, {"xu","ぅ"}, {"xe","ぇ"}, {"xo","ぉ"},
  {"la","ぁ"}, {"li","ぃ"}, {"lu","ぅ"}, {"le","ぇ"}, {"lo","ぉ"},
  {"xya","ゃ"}, {"xyu","ゅ"}, {"xyo","ょ"}, {"lya","ゃ"}, {"lyu","ゅ"}, {"lyo","ょ"},
  {"xtu","っ"}, {"ltu","っ"}, {"xtsu","っ"}, {"ltsu","っ"}, {"xwa","ゎ"}, {"lwa","ゎ"},
};
static int vowel(char c) { return c && strchr("aiueo", c); }
static void japanese_render(const char *keys, char *out, size_t capacity, int katakana, size_t *offsets) {
  const char *begin=keys;
  out[0] = 0;
  while (*keys) {
    if (offsets) offsets[keys-begin]=strlen(out);
    const struct Kana *best = NULL;
    size_t size = 0;
    for (unsigned i = 0; i < sizeof kana / sizeof kana[0]; ++i) {
      size_t n = strlen(kana[i].keys);
      if (n > size && !strncmp(keys, kana[i].keys, n)) {
        best = &kana[i];
        size = n;
      }
    }
    if (best) {
      for (const char *p = best->kana; *p;) {
        unsigned cp = next_unicode(&p);
        append_unicode(out, capacity, cp + (katakana ? 0x60 : 0));
      }
      keys += size;
    } else if (*keys == 'n' && (keys[1] == '\'' || (!vowel(keys[1]) && keys[1] != 'y'))) {
      append_unicode(out, capacity, katakana ? 0x30f3 : 0x3093);
      keys += 1 + (keys[1] == '\'' || (keys[1] == 'n' && !vowel(keys[2]) && keys[2] != 'y'));
    } else if (*keys >= 'a' && *keys <= 'z' && !vowel(*keys) &&
               (*keys == keys[1] || (*keys == 't' && !strncmp(keys + 1, "ch", 2)))) {
      append_unicode(out, capacity, katakana ? 0x30c3 : 0x3063);
      ++keys;
    } else {
      append_unicode(out, capacity, *keys == '-' ? 0x30fc : (unsigned char)*keys);
      ++keys;
    }
  }
}

/* 依 Unicode 音節順序列出字首、母音、收音。無法區分時採常見拼法，連字號可切開音節。 */
static const char *const leads[] = {
  "g","kk","n","d","tt","r","m","b","pp","s","ss","","j","jj","ch","k","t","p","h"
};
static const char *const vowels[] = {
  "a","ae","ya","yae","eo","e","yeo","ye","o","wa","wae","oe","yo","u","wo","we","wi","yu","eu","ui","i"
};
static const char *const tails[] = {
  "","k","kk","ks","n","nj","nh","t","l","lk","lm","lb","ls","lt","lp","lh",
  "m","p","ps","s","ss","ng","j","ch","kh","th","ph","h"
};
static const struct CodaAlias { const char *letters; unsigned index; } aliases[] = {
  {"g",1}, {"gs",3}, {"d",7}, {"r",8}, {"lg",9}, {"ld",13}, {"b",17}, {"bs",18}
};

static void syllable(const char *keys, const int *score, unsigned char *step, unsigned *code,
                     int *best, size_t prefix, unsigned lead, unsigned v, const char *ending, unsigned tail) {
  size_t n = strlen(ending);
  if (strncmp(keys + prefix, ending, n)) return;
  size_t total = prefix + n;
  /* 偏好完整轉換。多種切法皆可轉換時，偏好下一個音節具有字首。 */
  int weight = score[total] + 4 + (lead == 11 ? 2 : 0);
  if (weight < *best) {
    *best = weight;
    *step = (unsigned char)total;
    *code = 0xac00 + (lead * 21 + v) * 28 + tail;
  }
}
static void korean_render(const char *keys, char *out, size_t capacity, size_t *offsets) {
  int score[IME_CODE_MAX + 1];
  unsigned char step[IME_CODE_MAX];
  unsigned code[IME_CODE_MAX];
  size_t count = strlen(keys);
  if (count > IME_CODE_MAX) count = IME_CODE_MAX;
  score[count] = 0;
  for (size_t i = count; i-- > 0;) {
    const char *p = keys + i;
    step[i] = 1;
    code[i] = *p == '-' || *p == '\'' ? 0 : (unsigned char)*p;
    score[i] = score[i + 1] + (code[i] ? 100 : 0);
    for (unsigned lead = 0; lead < sizeof leads / sizeof leads[0]; ++lead) {
      size_t before = strlen(leads[lead]);
      if (strncmp(p, leads[lead], before)) continue;
      for (unsigned v = 0; v < sizeof vowels / sizeof vowels[0]; ++v) {
        size_t middle = strlen(vowels[v]);
        if (strncmp(p + before, vowels[v], middle)) continue;
        size_t prefix = before + middle;
        for (unsigned tail = 0; tail < sizeof tails / sizeof tails[0]; ++tail)
          syllable(p, score + i, &step[i], &code[i], &score[i], prefix, lead, v, tails[tail], tail);
        for (unsigned j = 0; j < sizeof aliases / sizeof aliases[0]; ++j)
          syllable(p, score + i, &step[i], &code[i], &score[i], prefix, lead, v, aliases[j].letters, aliases[j].index);
      }
    }
  }
  out[0] = 0;
  for (size_t i = 0; i < count; i += step[i]) {
    if (offsets) offsets[i]=strlen(out);
    if (code[i]) append_unicode(out, capacity, code[i]);
  }
}

void japanese_reading(const char *keys, char *out, size_t capacity, int katakana) {
  japanese_render(keys,out,capacity,katakana,NULL);
}
void korean_reading(const char *keys, char *out, size_t capacity) {
  korean_render(keys,out,capacity,NULL);
}
// 只在轉換單元的起點與結尾記錄位置，避免將假名、韓文音節截斷。
void ime_reading_map(unsigned method,const char *keys,char *out,size_t cap,int katakana,size_t *offsets) {
  size_t count=strlen(keys);
  if (count>IME_CODE_MAX || !cap) return;
  for (size_t i=0;i<count;i++) offsets[i]=(size_t)-1;
  if (method==IME_JAPANESE) japanese_render(keys,out,cap,katakana,offsets);
  else korean_render(keys,out,cap,offsets);
  offsets[count]=strlen(out);
}

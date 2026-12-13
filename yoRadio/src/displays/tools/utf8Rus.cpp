#include "Arduino.h"
#include "../../core/options.h"
#include "../dspcore.h"
#include "utf8Rus.h"
#if DSP_MODEL==DSP_SSD1322
static char foldOledAccent(uint16_t codepoint, bool uppercase) {
  switch (codepoint) {
    case 0x00C0: case 0x00C1: case 0x00C2: case 0x00C4: case 0x00C5: case 0x0102: case 0x0104: case 0x00C3: return 'A';
    case 0x00E0: case 0x00E1: case 0x00E2: case 0x00E4: case 0x00E5: case 0x0103: case 0x0105: case 0x00E3: return uppercase ? 'A' : 'a';
    case 0x00D0: case 0x010E: case 0x0110: return 'D';
    case 0x00F0: case 0x010F: case 0x0111: return uppercase ? 'D' : 'd';
    case 0x011E: return 'G';
    case 0x011F: return uppercase ? 'G' : 'g';
    case 0x0154: case 0x0158: return 'R';
    case 0x0155: case 0x0159: return uppercase ? 'R' : 'r';
    case 0x00C7: case 0x0106: case 0x010C: return 'C';
    case 0x00E7: case 0x0107: case 0x010D: return uppercase ? 'C' : 'c';
    case 0x00C8: case 0x00C9: case 0x00CA: case 0x00CB: case 0x0118: case 0x011A: return 'E';
    case 0x00E8: case 0x00E9: case 0x00EA: case 0x00EB: case 0x0119: case 0x011B: return uppercase ? 'E' : 'e';
    case 0x00D1: case 0x0143: case 0x0147: case 0x014A: return 'N';
    case 0x00F1: case 0x0144: case 0x0148: case 0x014B: return uppercase ? 'N' : 'n';
    case 0x00CD: case 0x00CC: case 0x00CE: case 0x00CF: case 0x0130: return 'I';
    case 0x00ED: case 0x00EC: case 0x00EE: case 0x00EF: case 0x0131: return uppercase ? 'I' : 'i';
    case 0x00D3: case 0x00D2: case 0x00D6: case 0x00D4: case 0x0150: case 0x00D5: case 0x00D8: return 'O';
    case 0x00F3: case 0x00F2: case 0x00F6: case 0x00F4: case 0x0151: case 0x00F5: case 0x00F8: return uppercase ? 'O' : 'o';
    case 0x00DA: case 0x00D9: case 0x00DB: case 0x00DC: case 0x0170: case 0x016E: return 'U';
    case 0x00FA: case 0x00F9: case 0x00FB: case 0x00FC: case 0x0171: case 0x016F: return uppercase ? 'U' : 'u';
    case 0x015E: case 0x0218: case 0x015A: case 0x0160: return 'S';
    case 0x015F: case 0x0219: case 0x015B: case 0x0161: return uppercase ? 'S' : 's';
    case 0x0162: case 0x021A: case 0x0164: case 0x0166: return 'T';
    case 0x0163: case 0x021B: case 0x0165: case 0x0167: return uppercase ? 'T' : 't';
    case 0x0141: case 0x0139: case 0x013D: return 'L';
    case 0x0142: case 0x013A: case 0x013E: return uppercase ? 'L' : 'l';
    case 0x0179: case 0x017B: case 0x017D: return 'Z';
    case 0x017A: case 0x017C: case 0x017E: return uppercase ? 'Z' : 'z';
    case 0x0178: case 0x00DD: return 'Y';
    case 0x00FF: case 0x00FD: return uppercase ? 'Y' : 'y';
    case 0x00A0: return ' ';
    case 0x00A1: return '!';
    case 0x00BF: return '?';
    case 0x00AB: case 0x00BB: return '"';
    case 0x02BC: return '\'';
    default: return '?';
  }
}
#endif

size_t strlen_utf8(const char* s) {
  size_t count = 0;
  while (*s) {
    count++;
    if ((*s & 0xF0) == 0xF0) { // 4-byte character
      s += 4;
    } else if ((*s & 0xE0) == 0xE0) { // 3-byte character
      s += 3;
    } else if ((*s & 0xC0) == 0xC0) { // 2-byte character
      s += 2;
    } else { // 1-byte character (ASCII)
      s += 1;
    }
  }
  return count;
}

char* utf8Rus(const char* str, bool uppercase) {
  static char out[BUFLEN];
  int outPos = 0;
#if defined(DSP_LCD) && !defined(LCD_RUS)
  static const char* mapD0[] = {
    "A","B","V","G","D","E","ZH","Z","I","Y",
    "K","L","M","N","O","P","R","S","T","U",
    "F","H","TS","CH","SH","SHCH","'","YU","'","E","YU","YA"
  };
#endif
#if defined(DSP_LCD) && defined(LCD_RUS)
  // except 0401 --> 0xa2 = Ё, 0451 --> 0xb5 = ё
  static const unsigned char utf_recode[] PROGMEM =
  {
    0x41,0xa0,0x42,0xa1,0xe0,0x45,0xa3,0xa4,0xa5,0xa6,0x4b,0xa7,0x4d,0x48,0x4f,
    0xa8,0x50,0x43,0x54,0xa9,0xaa,0x58,0xe1,0xab,0xac,0xe2,0xad,0xae,0x62,0xaf,0xb0,0xb1,
    0x61,0xb2,0xb3,0xb4,0xe3,0x65,0xb6,0xb7,0xb8,0xb9,0xba,0xbb,0xbc,0xbd,0x6f,
    0xbe,0x70,0x63,0xbf,0x79,0xe4,0x78,0xe5,0xc0,0xc1,0xe6,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7
  };
#endif
  for (int i = 0; str[i] && outPos < BUFLEN - 1; i++) {
    uint8_t c = (uint8_t)str[i];
#if DSP_MODEL==DSP_SSD1322
    if (c >= 0xC2 && c <= 0xDF && c != 0xD0 && c != 0xD1 &&
        (uint8_t(str[i+1]) & 0xC0) == 0x80) {
      const uint16_t codepoint = ((c & 0x1F) << 6) | (uint8_t(str[++i]) & 0x3F);
      // Metadata can use a base letter followed by a separate accent.
      switch (codepoint) {
        case 0x0300: case 0x0301: case 0x0302: case 0x0303:
        case 0x0306: case 0x0307: case 0x0308: case 0x030A:
        case 0x030B: case 0x030C: case 0x0326: case 0x0327: case 0x0328:
          continue;
      }
      const char* letters = nullptr;
      switch (codepoint) {
        case 0x00DE: letters = "TH"; break;
        case 0x00FE: letters = uppercase ? "TH" : "th"; break;
        case 0x00DF: letters = uppercase ? "SS" : "ss"; break;
        case 0x00C6: letters = "AE"; break;
        case 0x00E6: letters = uppercase ? "AE" : "ae"; break;
        case 0x0152: letters = "OE"; break;
        case 0x0153: letters = uppercase ? "OE" : "oe"; break;
      }
      if (letters) {
        for (; *letters && outPos < BUFLEN - 1; ++letters) out[outPos++] = *letters;
      } else {
        out[outPos++] = foldOledAccent(codepoint, uppercase);
      }
      continue;
    }
    if (c >= 0xE0 && c <= 0xF4) {
      unsigned trailing = c < 0xF0 ? 2 : 3;
      uint32_t codepoint = c & (c < 0xF0 ? 0x0F : 0x07);
      while (trailing && (uint8_t(str[i+1]) & 0xC0) == 0x80) {
        codepoint = (codepoint << 6) | (uint8_t(str[++i]) & 0x3F);
        --trailing;
      }
      char replacement = '?';
      if (!trailing) {
        switch (codepoint) {
          case 0x2018: case 0x2019: replacement = '\''; break;
          case 0x201C: case 0x201D: case 0x201E: replacement = '"'; break;
          case 0x2011: case 0x2013: case 0x2014: case 0x2212: replacement = '-'; break;
          case 0x202F: replacement = ' '; break;
          case 0x1E9E:
            for (int letter = 0; letter < 2 && outPos < BUFLEN - 1; ++letter) out[outPos++] = 'S';
            continue;
          case 0x2026:
            for (int dot = 0; dot < 3 && outPos < BUFLEN - 1; ++dot) out[outPos++] = '.';
            continue;
        }
      }
      out[outPos++] = replacement;
      continue;
    }
#endif
    if (c == 0xD0 && str[i+1]) {
      uint8_t n = (uint8_t)str[++i];
      if (n == 0x81) {                  // Ё
      #if defined(DSP_LCD) && !defined(LCD_RUS)
        const char* t = "YO";
        for (; *t && outPos < BUFLEN-1; t++) out[outPos++] = *t;
      #else
        out[outPos++] = uppercase ? 0xA8 : 0xB8;
      #endif
      } else if (n >= 144 && n <= 191) {
      #if defined(DSP_LCD) && !defined(LCD_RUS)
        if(n>=176) n-=32;
        const char* t = mapD0[n - 0x90];
        for (; *t && outPos < BUFLEN-1; t++) out[outPos++] = *t;
      #else
        #if defined(DSP_LCD) && defined(LCD_RUS)
          if(n>=176) n-=32;
          out[outPos++] = utf_recode[n - 0x90];
        #else
          uint8_t ch = n + 48;
          if(n>=176 && uppercase) ch-=32;
          out[outPos++] = ch;
        #endif
      #endif
      }
    } else if (c == 0xD1 && str[i+1]) {
      uint8_t n = (uint8_t)str[++i];
      if (n == 0x91) {                  // ё
      #if defined(DSP_LCD) && !defined(LCD_RUS)
        const char* t = "YO";
        for (; *t && outPos < BUFLEN-1; t++) out[outPos++] = *t;
      #else
        out[outPos++] = uppercase ? 0xA8 : 0xB8;
      #endif
      } else if (n >= 128 && n <= 143) {
      #if defined(DSP_LCD) && !defined(LCD_RUS)
        n+=16;
        const char* t = mapD0[n - 128];
        for (; *t && outPos < BUFLEN-1; t++) out[outPos++] = *t;
      #else
        #if defined(DSP_LCD) && defined(LCD_RUS)
          n+=16;
          out[outPos++] = utf_recode[n - 128];
        #else
          uint8_t ch = n + 112;
          if(uppercase) ch-=32;
          out[outPos++] = ch;
        #endif
      #endif
      }
    } else {                              // ASCII
    #if defined(DSP_LCD) && !defined(LCD_RUS)
      char ch = (char)toupper(c);
      if (ch == 7) ch = (char)165;
      if (ch == 9) ch = (char)223;
      out[outPos++] = ch;
    #else
      out[outPos++] = uppercase ? toupper(c) : c;
    #endif
    }
  }
  out[outPos] = 0;
  return out;
}


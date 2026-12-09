#pragma once
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"
#include <string>
#include <vector>

namespace perlin::ui {
    inline size_t NextWrapChar(const std::string& s, size_t pos) {
        if (pos >= s.size())
            return s.size();
        do {
            ++pos;
        } while (pos < s.size() && (static_cast<unsigned char>(s[pos]) & 0xc0) == 0x80);
        return pos;
    }
    struct WrappedSourceRange {
        size_t begin, end, carry;
    };
    inline std::vector<std::string> WrapFormattedText(const McFont& font, const std::string& text, int width,
                                                      std::vector<WrappedSourceRange>* ranges = nullptr) {
        std::vector<std::string> out;
        std::string rest = text;
        std::string carry;
        size_t offset = 0;
        const bool java = McFont::JavaMetrics();
        while (true) {
            const std::string full = carry + rest;
            if (font.Width(full) <= static_cast<float>(width) || rest.empty()) {
                out.push_back(full);
                if (ranges)
                    ranges->push_back({offset, offset + rest.size(), carry.size()});
                break;
            }
            size_t fit = 0, lastSpace = std::string::npos;
            int bracket = 0;
            // The running width of carry + rest[0, next), as McFont::Width measures it, kept
            // incrementally instead of re-measuring every prefix.
            bool bold = false;
            float run = 0.0f;
            {
                size_t k = 0;
                uint32_t cp;
                while (McFont::Next(carry, k, cp)) {
                    if (cp == 0xA7) {
                        uint32_t code;
                        if (McFont::Next(carry, k, code)) {
                            if (code == 'l' || code == 'L')
                                bold = true;
                            else if (code == 'r' || code == 'R')
                                bold = false;
                        }
                        continue;
                    }
                    const float adv = font.Advance(cp);
                    run += adv + (bold && adv > 0 ? 1.0f : 0.0f);
                }
            }
            for (size_t i = 0; i < rest.size();) {
                size_t next;
                if (rest.compare(i, 2, "\xC2\xA7") == 0 && i + 2 < rest.size()) {
                    next = NextWrapChar(rest, i + 2);
                    size_t k = i + 2;
                    uint32_t code = 0;
                    if (McFont::Next(rest, k, code)) {
                        if (code == 'l' || code == 'L')
                            bold = true;
                        else if (code == 'r' || code == 'R')
                            bold = false;
                    }
                } else {
                    next = NextWrapChar(rest, i);
                    size_t k = i;
                    uint32_t cp = 0;
                    if (McFont::Next(rest, k, cp) && cp != 0xA7) {
                        const float adv = font.Advance(cp);
                        run += adv + (bold && adv > 0 ? 1.0f : 0.0f);
                    }
                }
                if (run > static_cast<float>(width))
                    break;
                fit = next;
                if (!java && rest[i] == '[')
                    bracket++;
                else if (!java && rest[i] == ']' && bracket > 0)
                    bracket--;
                if (rest[i] == ' ' && bracket == 0) {
                    // GuiUtilRenderComponents.splitText (trimSpace false): the space starts
                    // the next line in 1.8.9.
                    lastSpace = java ? i : next;
                }
                i = next;
            }
            if (fit == 0)
                fit = NextWrapChar(rest, 0);
            size_t cut = fit;
            if (lastSpace != std::string::npos && fit < rest.size() && (!java || lastSpace > 0))
                cut = lastSpace;
            const std::string head = rest.substr(0, cut);
            out.push_back(carry + head);
            if (ranges)
                ranges->push_back({offset, offset + cut, carry.size()});
            offset += cut;

            FormatState state;
            const std::string line = carry + head;
            for (size_t i = 0; i < line.size();) {
                uint32_t cp = 0;
                if (!McFont::Next(line, i, cp))
                    break;
                uint32_t code = 0;
                if (cp == 0xA7 && McFont::Next(line, i, code))
                    state.Apply(code);
            }
            carry = state.Codes();
            rest = rest.substr(cut);
            if (rest.empty())
                break;
        }
        return out;
    }

}

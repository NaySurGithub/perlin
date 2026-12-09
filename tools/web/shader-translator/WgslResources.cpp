#include "WgslResources.hpp"
#include <algorithm>
#include <cctype>
#include <regex>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace perlin::jshader {
    namespace {
        std::string Trim(std::string_view s) {
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
                s.remove_prefix(1);
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
                s.remove_suffix(1);
            return std::string(s);
        }
        std::string Join(const std::vector<std::string>& args) {
            std::string out;
            for (const auto& arg : args) {
                if (!out.empty())
                    out += ", ";
                out += arg;
            }
            return out;
        }
        struct Call {
            size_t start, args;
            std::string name;
        };
        bool Arguments(const std::string& text, size_t start, size_t& end, std::vector<std::string>& out) {
            // Tint prints explicit generic types and balanced constructor calls.
            // Angle brackets in comparisons are not delimiters; the generic
            // comma cases we need are in type constructors or bitcast<>.
            int parens = 0, brackets = 0, generics = 0;
            size_t first = start;
            for (size_t i = start; i < text.size(); ++i) {
                const char ch = text[i];
                if (ch == '(')
                    ++parens;
                else if (ch == ')') {
                    if (!parens && !brackets) {
                        out.push_back(Trim(std::string_view(text).substr(first, i - first)));
                        end = i + 1;
                        return true;
                    }
                    --parens;
                } else if (ch == '[')
                    ++brackets;
                else if (ch == ']')
                    --brackets;
                else if (ch == '<' && !parens && !brackets) {
                    size_t begin = i;
                    while (begin && (std::isalnum(static_cast<unsigned char>(text[begin - 1])) ||
                                     text[begin - 1] == '_'))
                        --begin;
                    const auto name = std::string_view(text).substr(begin, i - begin);
                    if (generics || name == "bitcast" || name == "array" || name.starts_with("vec") ||
                        name.starts_with("mat"))
                        ++generics;
                } else if (ch == '>' && generics && !parens && !brackets)
                    --generics;
                else if (ch == ',' && !parens && !brackets && !generics) {
                    out.push_back(Trim(std::string_view(text).substr(first, i - first)));
                    first = i + 1;
                }
            }
            return false;
        }
    }

    bool AdaptWgslResources(std::string& wgsl, const std::unordered_set<uint32_t>& depthSlots,
                            std::string& error) {
        // Tint prints either abstract integer literals or explicit unsigned literals.
        static const std::regex groupFirst(R"(@group\(\s*(\d+)u?\s*\)\s*@binding\(\s*(\d+)u?\s*\)\s*var)");
        static const std::regex bindingFirst(R"(@binding\(\s*(\d+)u?\s*\)\s*@group\(\s*(\d+)u?\s*\)\s*var)");
        wgsl = std::regex_replace(wgsl, bindingFirst, "@group($2) @binding($1) var");
        wgsl = std::regex_replace(wgsl, groupFirst, "@group($1) @binding($2) var");
        static const std::regex declarations(
            R"(@group\(1\) @binding\((\d+)\) var\s+(\w+)\s*:\s*texture_2d\s*<\s*f32\s*>\s*;)");
        std::unordered_set<std::string> depthNames;
        struct Replacement {
            size_t pos, len;
            std::string text;
        };
        std::vector<Replacement> edits;
        for (std::sregex_iterator it(wgsl.begin(), wgsl.end(), declarations), last; it != last; ++it) {
            const auto& m = *it;
            const auto binding = static_cast<uint32_t>(std::stoul(m[1].str()));
            if (depthSlots.contains(binding)) {
                depthNames.insert(m[2].str());
                edits.push_back(
                    {static_cast<size_t>(m.position()), static_cast<size_t>(m.length()),
                     "@group(1) @binding(" + m[1].str() + ") var " + m[2].str() + ": texture_depth_2d;"});
            }
        }
        for (auto it = edits.rbegin(); it != edits.rend(); ++it)
            wgsl.replace(it->pos, it->len, it->text);
        static const std::regex calls(
            R"(\b(textureSample(?:Level|Bias|Grad)?|textureLoad|textureGather)\s*\()");
        std::vector<Call> work;
        for (std::sregex_iterator it(wgsl.begin(), wgsl.end(), calls), last; it != last; ++it)
            work.push_back({static_cast<size_t>(it->position()),
                            static_cast<size_t>(it->position() + it->length()), (*it)[1].str()});
        for (auto it = work.rbegin(); it != work.rend(); ++it) {
            const auto& call = *it;
            std::vector<std::string> args;
            size_t end = 0;
            if (!Arguments(wgsl, call.args, end, args)) {
                error = "invalid WGSL sampling expression";
                return false;
            }
            const size_t textureIndex = call.name == "textureGather" ? 1 : 0;
            if (args.size() <= textureIndex || !depthNames.contains(args[textureIndex]))
                continue;
            std::string replacement;
            const auto sample = [&](std::string_view fn) {
                return "vec4<f32>(" + std::string(fn) + "(" + Join(args) + "), 0.0, 0.0, 1.0)";
            };
            if (call.name == "textureLoad" && args.size() == 3)
                replacement = sample("textureLoad");
            else if (call.name == "textureSample" && (args.size() == 3 || args.size() == 4)) {
                args.insert(args.begin() + 3, "0i");
                replacement = sample("textureSampleLevel");
            } else if ((call.name == "textureSampleLevel" || call.name == "textureSampleBias") &&
                       (args.size() == 4 || args.size() == 5)) {
                args[3] = "0i";
                replacement = sample("textureSampleLevel");
            } else if (call.name == "textureSampleGrad" && (args.size() == 5 || args.size() == 6)) {
                args[3] = "0i";
                args.erase(args.begin() + 4);
                replacement = sample("textureSampleLevel");
            } else if (call.name == "textureGather" && args.size() >= 4) {
                const auto component = args.front();
                args.erase(args.begin());
                if (component == "0" || component == "0i" || component == "0u")
                    replacement = "textureGather(" + Join(args) + ")";
                else if (component == "1" || component == "1i" || component == "1u" || component == "2" ||
                         component == "2i" || component == "2u")
                    replacement = "vec4<f32>(0.0)";
                else if (component == "3" || component == "3i" || component == "3u")
                    replacement = "vec4<f32>(1.0)";
            }
            if (replacement.empty()) {
                error = "unsupported WebGPU depth operation: " + call.name;
                return false;
            }
            wgsl.replace(call.start, end - call.start, replacement);
        }
        // Unused resources must not generate phantom bind-group requirements.
        static const std::regex word(R"(\b[A-Za-z_]\w*\b)");
        std::unordered_map<std::string, size_t> uses;
        for (std::sregex_iterator it(wgsl.begin(), wgsl.end(), word), last; it != last; ++it)
            ++uses[it->str()];
        static const std::regex resource(
            R"(@group\(\d+\) @binding\(\d+\) var(?:<[^>]+>)?\s+(\w+)\s*:[^;]+;)");
        edits.clear();
        for (std::sregex_iterator it(wgsl.begin(), wgsl.end(), resource), last; it != last; ++it)
            if (uses[(*it)[1].str()] == 1)
                edits.push_back({static_cast<size_t>(it->position()), static_cast<size_t>(it->length()), {}});
        for (auto it = edits.rbegin(); it != edits.rend(); ++it)
            wgsl.erase(it->pos, it->len);
        return true;
    }
}

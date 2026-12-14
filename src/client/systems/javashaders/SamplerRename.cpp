#include "client/systems/javashaders/SamplerRename.hpp"

#include <algorithm>
#include <set>
#include <string>

namespace perlin::jshader {
    using glsl::IsOpaqueType;
    using glsl::IsQualifier;
    using glsl::IsType;
    using glsl::Tok;

    namespace {
        constexpr const char* kLocalPrefix = "iris_local_";

        struct SamplerUniforms {
            std::set<std::string> names;
            std::set<size_t> declarationTokens;

            bool Declares(size_t token) const {
                return declarationTokens.contains(token);
            }
            bool IsSampler(const Tok& t) const {
                return t.kind == Tok::Ident && names.contains(t.text);
            }
        };

        struct Scope {
            size_t declaration, begin, end;
            std::string name;
        };

        SamplerUniforms FindSamplerUniforms(const std::vector<Tok>& t) {
            SamplerUniforms found;
            for (size_t i = 0; i < t.size(); i++) {
                if (t[i].kind != Tok::Ident || t[i].text != "uniform")
                    continue;
                bool opaque = false;
                for (size_t k = i + 1; k < t.size() && t[k].text != ";"; k++) {
                    if (t[k].kind != Tok::Ident)
                        continue;
                    if (IsOpaqueType(t[k].text)) {
                        opaque = true;
                        continue;
                    }
                    if (opaque && !IsQualifier(t[k].text) && !IsType(t[k].text)) {
                        found.names.insert(t[k].text);
                        found.declarationTokens.insert(k);
                    }
                }
            }
            return found;
        }

        class TypeNames {
        public:
            explicit TypeNames(const std::vector<Tok>& tokens) : t(tokens) {
                for (size_t i = 0; i + 1 < t.size(); i++)
                    if (t[i].text == "struct" && t[i + 1].kind == Tok::Ident)
                        structs.insert(t[i + 1].text);
            }

            bool IsTypeAt(size_t k) const {
                return t[k].kind == Tok::Ident && !IsOpaqueType(t[k].text) &&
                       (IsType(t[k].text) || structs.contains(t[k].text));
            }

        private:
            const std::vector<Tok>& t;
            std::set<std::string> structs;
        };

        std::string Renamed(const std::string& name) {
            return kLocalPrefix + name;
        }

        void RenameMemberAccesses(std::vector<Tok>& t, const SamplerUniforms& samplers) {
            for (size_t i = 1; i < t.size(); i++)
                if (samplers.IsSampler(t[i]) && t[i - 1].text == ".")
                    t[i].text = Renamed(t[i].text);
        }

        size_t DeclarationStart(const std::vector<Tok>& t, size_t at, size_t headerStart) {
            size_t b = at;
            int d = 0;
            while (b > headerStart) {
                const std::string& y = t[b - 1].text;
                if (y == ")" || y == "]") {
                    d++;
                } else if (y == "(" || y == "[") {
                    if (d == 0)
                        break;
                    d--;
                } else if (d == 0 && (y == ";" || y == "{" || y == "}")) {
                    break;
                }
                b--;
            }
            while (b < at && t[b].kind == Tok::Ident && IsQualifier(t[b].text))
                b++;
            return b;
        }

        bool DeclaresLocal(const std::vector<Tok>& t, const TypeNames& types, size_t j, size_t headerStart) {
            if (j > 0 && types.IsTypeAt(j - 1))
                return true;
            if (j == 0 || t[j - 1].text != ",")
                return false;
            const size_t b = DeclarationStart(t, j, headerStart);
            if (b >= j || !types.IsTypeAt(b))
                return false;
            if (b > 0 && t[b - 1].text == "(")
                return false;
            return !(b + 1 < t.size() && t[b + 1].text == "(");
        }

        // The declaration is renamed, but its initializer still sees the old
        // scope (e.g. vec4 tex = texture(tex, uv)). Nested blocks must not
        // rename sampler references before or after the local's lifetime.
        size_t DeclaratorEnd(const std::vector<Tok>& t, size_t at, size_t limit) {
            int depth = 0;
            for (size_t k = at + 1; k < limit; ++k) {
                const auto& x = t[k].text;
                if (x == "(" || x == "[" || x == "{")
                    ++depth;
                else if (x == ")" || x == "]" || x == "}") {
                    if (depth == 0)
                        return k;
                    --depth;
                } else if (depth == 0 && (x == "," || x == ";")) {
                    return k;
                }
            }
            return limit;
        }

        std::vector<Scope> FindShadowingScopes(const std::vector<Tok>& t, const SamplerUniforms& samplers,
                                               const TypeNames& types) {
            std::vector<Scope> scopes;
            std::vector<size_t> ends(t.size(), t.size()), opens;
            for (size_t i = 0; i < t.size(); ++i) {
                const auto& x = t[i].text;
                if (x == "{" || x == "(") {
                    opens.push_back(i);
                } else if ((x == "}" || x == ")") && !opens.empty()) {
                    ends[opens.back()] = i + 1;
                    opens.pop_back();
                }
            }
            size_t headerStart = 0;
            std::vector<size_t> blocks, parens;
            for (size_t i = 0; i < t.size(); ++i) {
                const auto& x = t[i].text;
                if (x == "{") {
                    blocks.push_back(i);
                } else if (x == "}") {
                    if (!blocks.empty())
                        blocks.pop_back();
                    if (blocks.empty())
                        headerStart = i + 1;
                } else if (x == "(") {
                    parens.push_back(i);
                } else if (x == ")") {
                    if (!parens.empty())
                        parens.pop_back();
                } else if (x == ";" && blocks.empty() && parens.empty()) {
                    headerStart = i + 1;
                }
                if (!samplers.IsSampler(t[i]) || samplers.Declares(i) ||
                    !DeclaresLocal(t, types, i, headerStart))
                    continue;
                if (blocks.empty()) {
                    if (parens.empty())
                        continue; // a duplicate global declaration is invalid GLSL
                    // Function parameter (including prototypes).
                    const size_t body = ends[parens.front()];
                    const size_t end = body < t.size() && t[body].text == "{" ? ends[body] : body;
                    scopes.push_back({i, body, end, x});
                    continue;
                }
                size_t end = ends[blocks.back()];
                // A declaration in a for initializer is scoped to that loop.
                for (auto it = parens.rbegin(); it != parens.rend(); ++it) {
                    if (*it == 0 || t[*it - 1].text != "for")
                        continue;
                    const size_t body = ends[*it];
                    if (body < t.size()) {
                        if (t[body].text == "{")
                            end = std::min(end, ends[body]);
                        else
                            end = std::min(end, DeclaratorEnd(t, body, end) + 1);
                    }
                    break;
                }
                scopes.push_back({i, DeclaratorEnd(t, i, end), end, x});
            }
            return scopes;
        }

        void RenameInScopes(std::vector<Tok>& t, const SamplerUniforms& samplers,
                            const std::vector<Scope>& scopes) {
            for (const Scope& sc : scopes) {
                t[sc.declaration].text = Renamed(sc.name);
                for (size_t j = sc.begin; j < sc.end; ++j)
                    if (t[j].kind == Tok::Ident && t[j].text == sc.name && !samplers.Declares(j))
                        t[j].text = Renamed(sc.name);
            }
        }
    }

    void RenameShadowedSamplers(std::vector<Tok>& t) {
        const SamplerUniforms samplers = FindSamplerUniforms(t);
        if (samplers.names.empty())
            return;
        const TypeNames types(t);
        RenameMemberAccesses(t, samplers);
        RenameInScopes(t, samplers, FindShadowingScopes(t, samplers, types));
    }
}

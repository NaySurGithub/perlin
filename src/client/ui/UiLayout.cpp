#include "client/ui/UiLayout.hpp"
#include "client/ui/BackdropPolicy.hpp"
#include "client/ui/LabelText.hpp"
#include "client/ui/TenFont.hpp"
#include "client/ui/UiExpr.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <bit>
#include <initializer_list>
#include <optional>
#include <unordered_map>

namespace perlin::ui {
    namespace {
        constexpr float kUnknown = std::numeric_limits<float>::quiet_NaN();
        bool Known(float v) {
            return !std::isnan(v);
        }

        struct Term {
            enum Kind : uint8_t {
                Px,
                Pct,
                PctChildren,
                PctChildrenMax,
                PctSibling,
                PctX,
                PctY,
                Fill,
                Default
            };
            Kind kind = Px;
            double value = 0;
            int sign = 1;
        };
        // Nearly every authored dimension has one or two terms. Keep those inline;
        // longer expressions still retain their complete sequence of terms.
        class Dim {
        public:
            Dim() = default;
            Dim(std::initializer_list<Term> terms) {
                for (const Term& t : terms)
                    push_back(t);
            }
            void push_back(Term t) {
                if (count < local.size())
                    local[count] = t;
                else {
                    if (count == local.size())
                        overflow.assign(local.begin(), local.end());
                    overflow.push_back(t);
                }
                ++count;
            }
            bool empty() const { return count == 0; }
            const Term* begin() const { return count <= local.size() ? local.data() : overflow.data(); }
            const Term* end() const { return begin() + count; }

        private:
            std::array<Term, 4> local{};
            std::vector<Term> overflow;
            size_t count = 0;
        };

        Dim ParseDimUncached(const json::Value& v) {
            Dim dim;
            if (v.IsNumber()) {
                dim.push_back({Term::Px, v.number, 1});
                return dim;
            }
            if (!v.IsString())
                return dim;
            const std::string& s = v.string;
            size_t i = 0;
            int sign = 1;
            const auto skip = [&] {
                while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i])))
                    i++;
            };
            while (true) {
                skip();
                if (i >= s.size())
                    break;
                if (s[i] == '-' && dim.empty()) {
                    sign = -1;
                    i++;
                    skip();
                } else if (s[i] == '+' && dim.empty()) {
                    i++;
                    skip();
                }
                Term t;
                t.sign = sign;
                if (s.compare(i, 7, "default") == 0) {
                    t.kind = Term::Default;
                    i += 7;
                } else if (s.compare(i, 4, "fill") == 0) {
                    t.kind = Term::Fill;
                    i += 4;
                } else {
                    size_t j = i;
                    while (j < s.size() && (std::isdigit(static_cast<unsigned char>(s[j])) || s[j] == '.'))
                        j++;
                    if (j == i)
                        break;
                    t.value = std::atof(s.substr(i, j - i).c_str());
                    i = j;
                    if (i < s.size() && s[i] == '%') {
                        i++;
                        t.kind = Term::Pct;
                        if (s.compare(i, 2, "cm") == 0) {
                            t.kind = Term::PctChildrenMax;
                            i += 2;
                        } else if (s.compare(i, 2, "sm") == 0) {
                            t.kind = Term::PctSibling;
                            i += 2;
                        } else if (i < s.size() && s[i] == 'c') {
                            t.kind = Term::PctChildren;
                            i++;
                        } else if (i < s.size() && s[i] == 'x') {
                            t.kind = Term::PctX;
                            i++;
                        } else if (i < s.size() && s[i] == 'y') {
                            t.kind = Term::PctY;
                            i++;
                        }
                    } else if (s.compare(i, 2, "px") == 0) {
                        i += 2;
                    }
                }
                dim.push_back(t);
                skip();
                if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
                    sign = s[i] == '-' ? -1 : 1;
                    i++;
                } else {
                    sign = 1;
                }
            }
            return dim;
        }

        Dim ParseDim(const json::Value& v) {
            if (!v.IsString() || v.string.size() > 256)
                return ParseDimUncached(v);
            // Only immutable parsed syntax is shared across screens. The evaluated
            // parent/child sizes remain per node, per frame. Bound memory usage.
            thread_local std::unordered_map<std::string, Dim> parsed;
            if (const auto it = parsed.find(v.string); it != parsed.end())
                return it->second;
            Dim dim = ParseDimUncached(v);
            if (parsed.size() >= 4096)
                parsed.clear();
            parsed.emplace(v.string, dim);
            return dim;
        }

        struct DimContext {
            float parent = kUnknown;
            float parentX = kUnknown;
            float parentY = kUnknown;
            float children = kUnknown;
            float childrenMax = kUnknown;
            float sibling = kUnknown;
            float fill = kUnknown;
            float intrinsic = kUnknown;
            float defaultValue = kUnknown;
        };

        bool EvalDim(const Dim& dim, const DimContext& c, float& out) {
            double total = 0;
            for (const Term& t : dim) {
                double v = 0;
                switch (t.kind) {
                case Term::Px:
                    v = t.value;
                    break;
                case Term::Pct:
                    if (!Known(c.parent))
                        return false;
                    v = t.value / 100.0 * c.parent;
                    break;
                case Term::PctChildren:
                    if (!Known(c.children))
                        return false;
                    v = t.value / 100.0 * c.children;
                    break;
                case Term::PctChildrenMax:
                    if (!Known(c.childrenMax))
                        return false;
                    v = t.value / 100.0 * c.childrenMax;
                    break;
                case Term::PctSibling:
                    if (!Known(c.sibling))
                        return false;
                    v = t.value / 100.0 * c.sibling;
                    break;
                case Term::PctX:
                    if (!Known(c.parentX))
                        return false;
                    v = t.value / 100.0 * c.parentX;
                    break;
                case Term::PctY:
                    if (!Known(c.parentY))
                        return false;
                    v = t.value / 100.0 * c.parentY;
                    break;
                case Term::Fill:
                    if (Known(c.fill))
                        v = c.fill;
                    else if (Known(c.parent))
                        v = c.parent;
                    else
                        return false;
                    break;
                case Term::Default:
                    if (Known(c.intrinsic))
                        v = c.intrinsic;
                    else if (Known(c.defaultValue))
                        v = c.defaultValue;
                    else
                        return false;
                    break;
                }
                total += t.sign * v;
            }
            out = static_cast<float>(total);
            return true;
        }

        bool UsesKind(const Dim& dim, Term::Kind kind) {
            return std::ranges::any_of(dim, [&](const Term& t) { return t.kind == kind; });
        }
        bool UsesParent(const Dim& dim) {
            return std::ranges::any_of(
                dim, [](const Term& t) { return t.kind == Term::Pct || t.kind == Term::Fill; });
        }

        double Ease(const std::string& name, double t) {
            t = std::clamp(t, 0.0, 1.0);
            if (name.empty() || name == "linear")
                return t;
            const bool in = !name.starts_with("in_out_") && name.starts_with("in_");
            const bool out = name.starts_with("out_");
            const bool inOut = name.starts_with("in_out_");
            std::string kind = name;
            if (inOut)
                kind = name.substr(7);
            else if (in)
                kind = name.substr(3);
            else if (out)
                kind = name.substr(4);
            constexpr double kPi = 3.14159265358979323846;
            auto easeIn = [&](double x) -> double {
                if (kind == "sine")
                    return 1 - std::cos(x * kPi / 2);
                if (kind == "quad")
                    return x * x;
                if (kind == "cubic")
                    return x * x * x;
                if (kind == "quart")
                    return x * x * x * x;
                if (kind == "quint")
                    return x * x * x * x * x;
                if (kind == "expo")
                    return x == 0 ? 0 : std::pow(2.0, 10 * x - 10);
                if (kind == "circ")
                    return 1 - std::sqrt(1 - x * x);
                if (kind == "back") {
                    const double c1 = 1.70158;
                    return (c1 + 1) * x * x * x - c1 * x * x;
                }
                if (kind == "elastic") {
                    if (x == 0 || x == 1)
                        return x;
                    return -std::pow(2.0, 10 * x - 10) * std::sin((x * 10 - 10.75) * (2 * kPi / 3));
                }
                if (kind == "bounce") {
                    const double y = 1 - x;
                    const double n1 = 7.5625, d1 = 2.75;
                    double b;
                    if (y < 1 / d1)
                        b = n1 * y * y;
                    else if (y < 2 / d1) {
                        const double z = y - 1.5 / d1;
                        b = n1 * z * z + 0.75;
                    } else if (y < 2.5 / d1) {
                        const double z = y - 2.25 / d1;
                        b = n1 * z * z + 0.9375;
                    } else {
                        const double z = y - 2.625 / d1;
                        b = n1 * z * z + 0.984375;
                    }
                    return 1 - b;
                }
                if (kind == "spring") {
                    return 1 - std::exp(-6 * x) * std::cos(x * 2 * kPi * 2);
                }
                return x;
            };
            if (kind == "spring")
                return std::clamp(1 - std::exp(-6 * t) * std::cos(t * 4 * kPi), -0.5, 1.5);
            if (in)
                return easeIn(t);
            if (out)
                return 1 - easeIn(1 - t);
            if (inOut)
                return t < 0.5 ? easeIn(t * 2) / 2 : 1 - easeIn((1 - t) * 2) / 2;
            return t;
        }

        json::Value LerpJson(const json::Value& a, const json::Value& b, double t) {
            if (a.IsArray() && b.IsArray()) {
                json::Value out = json::Value::MakeArray();
                for (size_t i = 0; i < std::min(a.array.size(), b.array.size()); i++)
                    out.Push(LerpJson(a.array[i], b.array[i], t));
                return out;
            }
            if (a.IsNumber() && b.IsNumber())
                return json::Value(a.number + (b.number - a.number) * t);
            // Interpolate dimensions without dropping the units. In particular,
            // 100%c -> 0 folds a notification using its own child extent rather
            // than the viewport; mixed px/percent transitions retain both terms.
            const Dim ad = ParseDim(a), bd = ParseDim(b);
            if (ad.empty() || bd.empty())
                return t < 1 ? a : b;
            std::array<double, Term::Fill> terms{};
            for (const Term& term : ad) {
                if (term.kind >= Term::Fill)
                    return t < 1 ? a : b;
                terms[term.kind] += term.value * term.sign * (1 - t);
            }
            for (const Term& term : bd) {
                if (term.kind >= Term::Fill)
                    return t < 1 ? a : b;
                terms[term.kind] += term.value * term.sign * t;
            }
            constexpr const char* units[] = {"px", "%", "%c", "%cm", "%sm", "%x", "%y"};
            std::string value;
            for (size_t i = 0; i < terms.size(); ++i) {
                if (std::abs(terms[i]) < 0.000001)
                    continue;
                if (!value.empty())
                    value += terms[i] < 0 ? " - " : " + ";
                else if (terms[i] < 0)
                    value += '-';
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.6f", std::abs(terms[i]));
                value += buf;
                value += units[i];
            }
            return value.empty() ? json::Value(0.0) : json::Value(std::move(value));
        }

        struct Collection {
            std::string name;
            int index;
            std::string identity{};
            double age = 0;
        };

        class Evaluator {
        public:
            Evaluator(const UiData& data, const UiServices& services) : data(data), services(services) {}

            std::unique_ptr<LNode> Instantiate(const Node& node,
                                               const std::vector<Collection>& outerCollections,
                                               const Vars* factoryVars, int parentLayer, float inheritedAlpha,
                                               bool parentEnabled = true, bool parentVisible = true,
                                               const char* runtimeName = nullptr) {
                auto n = std::make_unique<LNode>();
                n->src = &node;
                n->type = node.type;
                n->id = runtimeName ? runtimeName : node.name;
                NameScope scope{activeScope, n.get()};
                ScopeGuard guard{activeScope, scope};
                scope.names[n->id] = n.get();
                scope.names[node.name] = n.get();
                const auto finish = [&]() -> std::unique_ptr<LNode> {
                    if (scope.parent) {
                        // Do not export pointers to children pruned by a deferred visibility binding.
                        if (n->visible) {
                            for (const auto& [name, ptr] : scope.names)
                                scope.parent->names.insert_or_assign(name, ptr);
                        }
                        scope.parent->names.insert_or_assign(n->id, n.get());
                        scope.parent->direct.insert_or_assign(n->id, n.get());
                    }
                    return std::move(n);
                };

                // A factory may be limited to one wrapper even when its descendants bind
                // arbitrary explicit rows. Never let the wrapper's row zero mask these rows.
                std::vector<Collection> scoped = outerCollections;
                if (const json::Value* cn = node.props.Find("collection_name");
                    cn && cn->IsString() && !cn->string.empty() && node.type != "grid") {
                    if (scoped.empty() || scoped.back().name != cn->string)
                        scoped.push_back({cn->string, -1});
                }
                if (const json::Value* ci = node.props.Find("collection_index"); ci && ci->IsNumber()) {
                    std::string collection;
                    if (const auto* cn = node.props.Find("collection_name"); cn && cn->IsString())
                        collection = cn->string;
                    if (collection.empty())
                        for (const auto& binding : node.bindings) {
                            const auto* type = binding.Find("binding_type");
                            const auto* name = binding.Find("binding_collection_name");
                            if (type &&
                                (type->StringOr("") == "collection_details" ||
                                 (scoped.empty() && type->StringOr("") == "collection")) &&
                                name && name->IsString()) {
                                collection = name->string;
                                break;
                            }
                        }
                    const int index = static_cast<int>(std::clamp(ci->number, -1.0, 1048576.0));
                    auto found = std::find_if(scoped.rbegin(), scoped.rend(), [&](const Collection& c) {
                        return collection.empty() || c.name == collection;
                    });
                    if (found != scoped.rend()) {
                        const std::string name = found->name;
                        scoped.push_back({name, index});
                    } else if (!collection.empty()) {
                        scoped.push_back({collection, index});
                    }
                }
                const std::vector<Collection>& collections = scoped;
                if (!collections.empty()) {
                    n->collection = collections.back().name;
                    n->index = collections.back().index;
                }
                // Include the full collection ancestry, not only the innermost row.
                // Nested factories otherwise share animation/once-binding state.
                n->instanceKey = node.path.empty() ? node.name : node.path;
                for (const auto& c : collections) {
                    n->instanceKey +=
                        "|" + c.name + ":" + (c.identity.empty() ? std::to_string(c.index) : c.identity);
                    if (!c.identity.empty())
                        n->initialAnimationAge = c.age;
                }
                // Chat factory callbacks inject the original unwrapped line as
                // #text for descendants, including packs without a collection binding.
                for (auto it = collections.rbegin(); it != collections.rend(); ++it) {
                    if (it->name != "chat_text_grid")
                        continue;
                    n->rawChatIndex = it->index;
                    break;
                }
                std::optional<Vars> instanceVars;
                if (!node.conditionalVariables.empty()) {
                    instanceVars.emplace(factoryVars ? *factoryVars : Vars{});
                    for (const auto& condition : node.conditionalVariables) {
                        const auto* requiresValue = condition.Find("requires");
                        if (requiresValue && !Truthy(ResolveValue(*n, *requiresValue, &*instanceVars)))
                            continue;
                        for (const auto& [key, value] : condition.object) {
                            if (!key.starts_with('$'))
                                continue;
                            const auto split = key.find('|');
                            const auto name = key.substr(0, split);
                            if (split != std::string::npos && key.substr(split + 1) == "default" &&
                                instanceVars->contains(name))
                                continue;
                            instanceVars->insert_or_assign(name, ResolveValue(*n, value, &*instanceVars));
                        }
                    }
                }
                const Vars* vars = instanceVars ? &*instanceVars : factoryVars;
                bool deferredView = false;
                for (const json::Value& b : node.bindings) {
                    if (!b.IsObject() || !b.Find("binding_type") ||
                        b.Find("binding_type")->StringOr("") != "view")
                        continue;
                    const json::Value* sc = b.Find("source_control_name");
                    if (sc && sc->IsString() && !sc->string.empty() && sc->string != node.name)
                        deferredView = true;
                }
                ApplyBindings(*n, collections, vars, parentVisible);
                ResolveProps(*n, vars);
                n->enabled = parentEnabled && n->Bool("enabled", true);

                if (const json::Value* ignored = n->p.Find("ignored"); ignored && Truthy(*ignored))
                    return nullptr;

                bool visible = true;
                if (const json::Value* v = n->p.Find("visible"))
                    visible = Truthy(*v) || (v->IsString() && v->string.empty());

                if (const json::Value* v = n->bag.Find("#visible"))
                    visible = Truthy(*v);
                n->visible = visible;
                if (services.anim && services.anim->destroyed.contains(n->instanceKey)) {
                    services.anim->destroyedSeen.insert(n->instanceKey);
                    return nullptr;
                }
                if (visible)
                    ApplyAnimations(*n, AnimKey(*n), vars);

                n->layer = parentLayer + static_cast<int>(n->Num("layer", 0));
                float alpha = 1.0f;
                if (const json::Value* a = n->p.Find("alpha")) {
                    if (a->IsNumber())
                        alpha = static_cast<float>(a->number);
                    else if (a->IsString() && !a->string.empty() && a->string[0] == '@') {
                        const bool known = a->string.contains("background") ||
                                           a->string.contains("item_name") ||
                                           a->string.contains("actionbar") || a->string.contains("title") ||
                                           a->string.contains("chat");
                        if (!known && services.anim && services.animDef) {
                            std::unordered_map<std::string, json::Value> out;
                            RunAnimation(a->string, n->src->ns, AnimKey(*n) + "|" + a->string, n.get(), out,
                                         vars);
                            const auto it = out.find("alpha");
                            alpha = it != out.end() && it->second.IsNumber()
                                        ? static_cast<float>(it->second.number)
                                        : 1.0f;
                        } else {
                            alpha = AnimatedAlpha(a->string, n->instanceKey);
                        }
                    }
                }
                if (const json::Value* a = n->bag.Find("#alpha"); a && a->IsNumber())
                    alpha = static_cast<float>(a->number);
                alpha = std::clamp(alpha, 0.0f, 1.0f);
                n->alpha = inheritedAlpha * alpha;
                const bool propagate =
                    n->Bool("propagate_alpha", false) ||
                    (n->bag.Find("#propagateAlpha") && Truthy(*n->bag.Find("#propagateAlpha")));
                n->descendantAlpha = inheritedAlpha * (propagate ? alpha : 1.0f);

                if (n->type == "label") {
                    n->text = ResolveText(*n, vars);
                }
                // A parent can depend on one of its descendants. Do not discard
                // that subtree before the deferred source has had a chance to bind.
                if (!n->visible && !deferredView)
                    return finish();

                auto addKid = [&](std::unique_ptr<LNode> kid) {
                    if (kid)
                        n->kids.push_back(std::move(kid));
                };
                // Evaluate source siblings first while preserving authored paint/layout order.
                // Cyclic references are bounded and never recursively instantiate forever.
                const size_t childCount = node.children.size();
                const bool ordered =
                    childCount > 1 && std::ranges::any_of(node.children, [](const auto& child) {
                        return std::ranges::any_of(child->bindings, [](const auto& b) {
                            return b.Find("source_control_name") != nullptr;
                        });
                    });
                if (!ordered) {
                    for (const auto& child : node.children)
                        addKid(Instantiate(*child, collections, vars, n->layer, n->descendantAlpha,
                                           n->enabled, parentVisible && n->visible));
                } else {
                    std::vector<std::unique_ptr<LNode>> built(childCount);
                    std::vector<uint8_t> marks(childCount, 0);
                    std::unordered_map<std::string, size_t> childNames;
                    for (size_t i = 0; i < childCount; ++i)
                        childNames.try_emplace(node.children[i]->name, i);
                    auto buildChild = [&](auto&& self, size_t i) -> void {
                        if (marks[i])
                            return;
                        marks[i] = 1;
                        for (const auto& binding : node.children[i]->bindings) {
                            const auto* source = binding.Find("source_control_name");
                            if (!source || !source->IsString())
                                continue;
                            const auto found = childNames.find(ControlName(source->string));
                            if (found != childNames.end() && found->second != i && !marks[found->second])
                                self(self, found->second);
                        }
                        built[i] = Instantiate(*node.children[i], collections, vars, n->layer,
                                               n->descendantAlpha, n->enabled, parentVisible && n->visible);
                        marks[i] = 2;
                    };
                    for (size_t i = 0; i < childCount; ++i)
                        buildChild(buildChild, i);
                    for (auto& child : built)
                        addKid(std::move(child));
                }
                if (deferredView) {
                    ApplyBindings(*n, collections, vars, parentVisible);
                    ResolveProps(*n, vars, true);
                    n->enabled = parentEnabled && n->Bool("enabled", true);

                    if (n->type == "label")
                        n->text = ResolveText(*n, vars);
                    bool nowVisible = true;
                    if (const json::Value* v = n->p.Find("visible"))
                        nowVisible = Truthy(*v) || (v->IsString() && v->string.empty());
                    if (const json::Value* v = n->bag.Find("#visible"))
                        nowVisible = Truthy(*v);
                    n->visible = nowVisible;
                    if (!nowVisible) {
                        n->visible = false;
                        n->kids.clear();
                        return finish();
                    }
                }

                if (node.gridTemplate) {
                    int cols = 1, rows = 1;
                    GridDimensions(*n, cols, rows);
                    const std::string collection = n->Str("collection_name");
                    int count = std::max(0, cols * rows);
                    if (!collection.empty())
                        count = std::min(count, data.CollectionSize(collection));

                    if (const std::string rescale = n->Str("grid_rescaling_type");
                        rescale == "horizontal" || rescale == "vertical") {
                        int maxItems = -1;
                        if (const json::Value* m = n->bag.Find("#maximum_grid_items"); m && m->IsNumber())
                            maxItems = static_cast<int>(std::clamp(m->NumberOr(0), -1.0, 16384.0));
                        else if (const json::Value* m = n->p.Find("maximum_grid_items"); m && m->IsNumber())
                            maxItems = static_cast<int>(std::clamp(m->NumberOr(0), -1.0, 16384.0));
                        if (collection.empty())
                            count = std::max(0, maxItems);
                        else
                            count = maxItems >= 0 ? std::min(maxItems, data.CollectionSize(collection))
                                                  : data.CollectionSize(collection);
                    }
                    count = std::clamp(count, 0, 16384);
                    for (int i = 0; i < count; i++) {
                        std::vector<Collection> inner = collections;
                        if (!collection.empty())
                            inner.push_back({collection, i});
                        addKid(Instantiate(*node.gridTemplate, inner, vars, n->layer, n->descendantAlpha,
                                           n->enabled, parentVisible && n->visible));
                    }
                }
                if (!node.factoryControls.empty()) {
                    std::string name = node.name;
                    int limit = 16384;
                    const json::Value* f = n->p.Find("factory");
                    if (f && f->IsObject()) {
                        if (const json::Value* fn = f->Find("name"); fn && fn->IsString())
                            name = fn->string;
                        if (const auto* max = f->Find("max_children_size"); max && max->IsNumber())
                            limit = static_cast<int>(std::clamp(max->number, 0.0, 16384.0));
                    }
                    if (const auto* max = n->p.Find("max_children_size"); max && max->IsNumber())
                        limit = std::min(limit, static_cast<int>(std::clamp(max->number, 0.0, 16384.0)));
                    const auto compile = [&](const FactoryControl& entry) -> std::shared_ptr<Node> {
                        if (entry.second)
                            return entry.second;
                        if (entry.deferred && services.factoryTemplate)
                            return services.factoryTemplate(*entry.deferred);
                        return {};
                    };
                    int generated = 0;
                    bool expanded = false;
                    if (const json::Value* count = n->bag.Find("#collection_length");
                        count && count->IsNumber() && node.factoryControls.size() == 1) {
                        const std::string c = n->Str("collection_name");
                        const int total =
                            static_cast<int>(std::clamp(count->number, 0.0, static_cast<double>(limit)));
                        expanded = true;
                        for (int i = 0; i < total; i++) {
                            std::vector<Collection> inner = collections;
                            if (!inner.empty() && inner.back().name == c && inner.back().index < 0)
                                inner.back().index = i;
                            else if (!c.empty())
                                inner.push_back({c, i});
                            auto tmpl = compile(node.factoryControls.front());
                            if (!tmpl)
                                break;
                            auto kid = Instantiate(*tmpl, inner, vars, n->layer, n->descendantAlpha,
                                                   n->enabled, parentVisible && n->visible);
                            if (kid) {
                                kid->fromFactory = true;
                                ++generated;
                            }
                            addKid(std::move(kid));
                        }
                    }
                    if (const json::Value* ids = n->bag.Find("#collection_length"); ids && ids->IsArray()) {
                        expanded = true;
                        int index = 0;
                        for (const json::Value& id : ids->array) {
                            if (generated >= limit)
                                break;
                            if (id.IsString())
                                for (const auto& entry : node.factoryControls)
                                    if (entry.first == id.string) {
                                        std::vector<Collection> inner = collections;
                                        if (const std::string c = n->Str("collection_name"); !c.empty())
                                            inner.push_back({c, index});
                                        auto tmpl = compile(entry);
                                        if (!tmpl)
                                            break;
                                        auto kid =
                                            Instantiate(*tmpl, inner, vars, n->layer, n->descendantAlpha,
                                                        n->enabled, parentVisible && n->visible);
                                        if (kid) {
                                            kid->fromFactory = true;
                                            ++generated;
                                        }
                                        addKid(std::move(kid));
                                        break;
                                    }
                            index++;
                        }
                    }
                    if (!expanded)
                        for (const FactoryItem& item : data.Factory(name)) {
                            if (generated >= limit)
                                break;
                            for (const auto& entry : node.factoryControls)
                                if (entry.first == item.id) {
                                    std::vector<Collection> inner = collections;
                                    if (!item.collection.empty())
                                        inner.push_back(
                                            {item.collection, item.index, item.identity, item.age});
                                    Vars combined = vars ? *vars : Vars{};
                                    for (const auto& [key, val] : item.vars)
                                        combined.insert_or_assign(key, val);
                                    auto tmpl = compile(entry);
                                    if (!tmpl)
                                        break;
                                    auto kid =
                                        Instantiate(*tmpl, inner, &combined, n->layer, n->descendantAlpha,
                                                    n->enabled, parentVisible && n->visible,
                                                    name == "chat_item_factory" ? "chat_grid_item" : nullptr);
                                    if (kid) {
                                        kid->fromFactory = true;
                                        ++generated;
                                    }
                                    addKid(std::move(kid));
                                    break;
                                }
                        }
                }
                return finish();
            }

            void Measure(LNode& n, float pw, float ph, float fillW, float fillH, float sibW, float sibH,
                         bool viewport = false) {
                const std::array<float, 7> inputs{pw, ph, fillW, fillH, sibW, sibH, viewport ? 1.0f : 0.0f};
                if (n.measured &&
                    std::equal(inputs.begin(), inputs.end(), n.measureInputs.begin(),
                               [](float a, float b) { return a == b || (std::isnan(a) && std::isnan(b)); }))
                    return;
                n.measured = true;
                n.measureInputs = inputs;
                n.dependsW = n.dependsH = false;
                const bool isStack = n.type == "stack_panel";
                const bool isGrid = n.type == "grid";

                Dim wd, hd;
                SizeSpecs(n, wd, hd);
                if (viewport) {
                    wd = {{Term::Px, pw, 1}};
                    hd = {{Term::Px, ph, 1}};
                }
                n.dependsW = UsesParent(wd) || UsesKind(wd, Term::Default);
                n.dependsH = UsesParent(hd) || UsesKind(hd, Term::Default);

                float intrinsicW = kUnknown, intrinsicH = kUnknown;
                Intrinsic(n, pw, wd, intrinsicW, intrinsicH);

                float w = kUnknown, h = kUnknown;
                auto resolve = [&]() {
                    DimContext cw, ch;
                    cw.parent = pw;
                    ch.parent = ph;

                    cw.parentX = ch.parentX = w;
                    cw.parentY = ch.parentY = h;
                    cw.fill = fillW;
                    ch.fill = fillH;
                    cw.sibling = sibW;
                    ch.sibling = sibH;
                    cw.intrinsic = intrinsicW;
                    ch.intrinsic = intrinsicH;
                    cw.defaultValue = pw;
                    ch.defaultValue = ph;
                    for (int pass = 0; pass < 2; ++pass) {
                        cw.parentX = w;
                        cw.parentY = h;
                        if (!Known(w) && EvalDim(wd, cw, w) && !viewport)
                            ClampSize(n, pw, ph, w, h, 0);
                        ch.parentX = w;
                        ch.parentY = h;
                        if (!Known(h) && EvalDim(hd, ch, h) && !viewport)
                            ClampSize(n, pw, ph, w, h, 1);
                    }
                };
                resolve();

                if (!viewport)
                    ClampSize(n, pw, ph, w, h);
                const bool wKnown0 = Known(w), hKnown0 = Known(h);
                const float w0 = w, h0 = h;

                const bool needsChildrenW =
                    UsesKind(wd, Term::PctChildren) || UsesKind(wd, Term::PctChildrenMax);
                const bool needsChildrenH =
                    UsesKind(hd, Term::PctChildren) || UsesKind(hd, Term::PctChildrenMax);
                const bool inheritW = n.Bool("inherit_max_sibling_width", false),
                           inheritH = n.Bool("inherit_max_sibling_height", false);
                const bool needsSiblingW = UsesKind(wd, Term::PctSibling) || inheritW;
                const bool needsSiblingH = UsesKind(hd, Term::PctSibling) || inheritH;
                n.needSibW = needsSiblingW;
                n.needSibH = needsSiblingH;

                std::vector<LNode*> live;
                for (auto& k : n.kids)
                    if (k->visible)
                        live.push_back(k.get());

                const bool vertical = isStack && StackVertical(n);
                MeasureChildren(n, live, w, h, isStack, vertical, isGrid);

                float sumW = 0, sumH = 0, maxW = 0, maxH = 0;
                if (isGrid) {
                    GridExtent(n, live, Known(w) ? w : n.w, Known(h) ? h : n.h, sumW, sumH);
                    maxW = sumW;
                    maxH = sumH;
                } else {

                    std::vector<std::string> resting;
                    if (n.type == "button" || n.type == "edit_box") {
                        for (const char* key : {"hover_control", "pressed_control", "locked_control"})
                            if (const std::string name = n.Str(key);
                                !name.empty() && name != n.Str("default_control"))
                                resting.push_back(name);
                    } else if (n.type == "toggle" || n.type == "dropdown") {
                        for (const char* key :
                             {"checked_control", "checked_hover_control", "unchecked_hover_control",
                              "checked_locked_control", "unchecked_locked_control",
                              "checked_locked_hover_control", "unchecked_locked_hover_control"})
                            if (const std::string name = n.Str(key);
                                !name.empty() && name != n.Str("unchecked_control"))
                                resting.push_back(name);
                    }
                    for (LNode* k : live) {
                        if (std::ranges::find(resting, k->id) != resting.end())
                            continue;
                        maxW = std::max(maxW, k->w);
                        maxH = std::max(maxH, k->h);
                        sumW += k->w;
                        sumH += k->h;
                    }
                }
                {
                    DimContext cw, ch;
                    cw.parent = pw;
                    ch.parent = ph;
                    cw.parentX = ch.parentX = w;
                    cw.parentY = ch.parentY = h;
                    cw.fill = fillW;
                    ch.fill = fillH;
                    cw.sibling = sibW;
                    ch.sibling = sibH;
                    cw.intrinsic = intrinsicW;
                    ch.intrinsic = intrinsicH;
                    cw.defaultValue = pw;
                    ch.defaultValue = ph;
                    cw.childrenMax = maxW;
                    ch.childrenMax = maxH;

                    cw.children = isStack && vertical ? maxW : sumW;
                    ch.children = isStack && !vertical ? maxH : sumH;
                    for (int pass = 0; pass < 2; ++pass) {
                        cw.parentX = w;
                        cw.parentY = h;
                        if (!Known(w) || needsChildrenW) {
                            float t = kUnknown;
                            if (EvalDim(wd, cw, t)) {
                                w = t;
                                if (!viewport)
                                    ClampSize(n, pw, ph, w, h, 0);
                            }
                        }
                        ch.parentX = w;
                        ch.parentY = h;
                        if (!Known(h) || needsChildrenH) {
                            float t = kUnknown;
                            if (EvalDim(hd, ch, t)) {
                                h = t;
                                if (!viewport)
                                    ClampSize(n, pw, ph, w, h, 1);
                            }
                        }
                    }
                }
                if (!Known(w))
                    w = 0;
                if (!Known(h))
                    h = 0;
                if (inheritW && Known(sibW))
                    w = std::max(w, sibW);
                if (inheritH && Known(sibH))
                    h = std::max(h, sibH);
                if (!viewport) {
                    ClampSize(n, pw, ph, w, h);
                    // If an independently resolved dimension was constrained after
                    // measuring its content or siblings, recompute its dependent
                    // own-axis rule from the final size rather than the old size.
                    if (UsesKind(hd, Term::PctX) && !UsesKind(wd, Term::PctY) && !needsChildrenH) {
                        DimContext c;
                        c.parent = ph;
                        c.parentX = w;
                        c.parentY = h;
                        c.fill = fillH;
                        c.sibling = sibH;
                        c.intrinsic = intrinsicH;
                        c.defaultValue = ph;
                        float t = kUnknown;
                        if (EvalDim(hd, c, t)) {
                            h = t;
                            ClampSize(n, pw, ph, w, h, 1);
                        }
                    } else if (UsesKind(wd, Term::PctY) && !UsesKind(hd, Term::PctX) && !needsChildrenW) {
                        DimContext c;
                        c.parent = pw;
                        c.parentX = w;
                        c.parentY = h;
                        c.fill = fillW;
                        c.sibling = sibW;
                        c.intrinsic = intrinsicW;
                        c.defaultValue = pw;
                        float t = kUnknown;
                        if (EvalDim(wd, c, t)) {
                            w = t;
                            ClampSize(n, pw, ph, w, h, 0);
                        }
                    }
                }
                n.w = std::isfinite(w) ? std::max(0.0f, w) : 0.0f;
                n.h = std::isfinite(h) ? std::max(0.0f, h) : 0.0f;

                {
                    bool redo = false;
                    for (LNode* k : live)
                        if ((k->dependsW && (!wKnown0 || w0 != n.w)) ||
                            (k->dependsH && (!hKnown0 || h0 != n.h)))
                            redo = true;
                    if (redo)
                        MeasureChildren(n, live, n.w, n.h, isStack, vertical, isGrid);
                }
            }

            void Place(LNode& n, float ax, float ay) {
                n.ax = ax;
                n.ay = ay;
                if (n.type == "label")
                    WrapFinal(n);
                std::vector<LNode*> live;
                for (auto& k : n.kids)
                    if (k->visible)
                        live.push_back(k.get());
                if (n.type == "stack_panel") {
                    const bool vertical = StackVertical(n);
                    if (n.Bool("use_priority", false)) {
                        const float available = vertical ? n.h : n.w;
                        float required = 0;
                        for (const LNode* k : live)
                            if (k->Str("priority_rule") != "show_when_controls_are_hidden")
                                required += vertical ? k->h : k->w;
                        if (required <= available) {
                            for (LNode* k : live)
                                if (k->Str("priority_rule") == "show_when_controls_are_hidden")
                                    k->visible = false;
                        } else if (available > 0) {
                            auto ordered = live;
                            std::stable_sort(ordered.begin(), ordered.end(),
                                             [](const LNode* a, const LNode* b) {
                                                 return a->Num("priority", 0) < b->Num("priority", 0);
                                             });
                            float remaining = available;
                            for (LNode* k : ordered) {
                                const float extent = vertical ? k->h : k->w;
                                if (k->Num("priority", 0) <= 0 || extent <= remaining)
                                    remaining -= extent;
                                else
                                    k->visible = false;
                            }
                        }
                        std::erase_if(live, [](const LNode* k) { return !k->visible; });
                    }
                    const bool childAnchors = n.Bool("use_child_anchors", false);
                    float cursor = 0;
                    for (LNode* k : live) {
                        float ox = 0, oy = 0;
                        Offset(*k, n.w, n.h, ox, oy);
                        if (vertical) {
                            float cx = 0, cy = 0;
                            if (childAnchors)
                                AnchorPosition(*k, n.w, n.h, cx, cy);
                            k->x = cx + ox;
                            k->y = cursor + oy;
                            cursor += k->h;
                        } else {
                            float cx = 0, cy = 0;
                            if (childAnchors)
                                AnchorPosition(*k, n.w, n.h, cx, cy);
                            k->x = cursor + ox;
                            k->y = cy + oy;
                            cursor += k->w;
                        }
                        Place(*k, ax + k->x, ay + k->y);
                    }
                } else if (n.type == "grid") {
                    PlaceGrid(n, live, ax, ay);
                } else {
                    for (LNode* k : live) {
                        float ox = 0, oy = 0;
                        Offset(*k, n.w, n.h, ox, oy);
                        float cx = 0, cy = 0;
                        AnchorPosition(*k, n.w, n.h, cx, cy);
                        k->x = cx + ox;
                        k->y = cy + oy;
                        Place(*k, ax + k->x, ay + k->y);
                    }
                }
            }

            void FitScrollbars(LNode& n) {
                if (!n.visible)
                    return;
                if (n.type == "scroll_view") {
                    const std::string vpName =
                        n.Str("scroll_view_port", n.Str("scrolling_view_port", "scrolling_view_port"));
                    const std::string contentName =
                        n.Str("scroll_content", n.Str("scrolling_content", "scrolling_content"));
                    const std::string trackName = n.Str("scrollbar_track", "scrollbar_track");
                    const std::string boxName = n.Str("scrollbar_box", "scrollbar_box");
                    LNode *viewport = nullptr, *track = nullptr, *thumb = nullptr;
                    const auto find = [&](const auto& self, LNode& parent) -> void {
                        for (auto& child : parent.kids) {
                            if (!child->visible || child->type == "scroll_view")
                                continue;
                            if (!viewport && child->id == vpName)
                                viewport = child.get();
                            if (!track && (child->id == trackName || child->type == "scroll_track"))
                                track = child.get();
                            if (!thumb && (child->id == boxName || child->type == "scrollbar_box"))
                                thumb = child.get();
                            self(self, *child);
                        }
                    };
                    find(find, n);
                    if (viewport && track && thumb && viewport->h > 0 && track->h > 0 && thumb->w > 0) {
                        float content = 0;
                        bool named = false;
                        for (const auto& child : viewport->kids) {
                            if (!child->visible)
                                continue;
                            if (child->id == contentName) {
                                if (!named)
                                    content = 0;
                                named = true;
                            } else if (named)
                                continue;
                            content = std::max(content, child->ay + child->h - viewport->ay);
                        }
                        const float range = std::max(0.0f, content - viewport->h);
                        const float fraction = content > viewport->h ? viewport->h / content : 1.0f;
                        const float height =
                            std::clamp(track->h * fraction, std::min(8.0f, track->h), track->h);
                        const float travel = std::max(0.0f, track->h - height);
                        const float offset =
                            range > 0 ? std::clamp(services.scrollOffset / range, 0.0f, 1.0f) * travel : 0.0f;
                        const float width = thumb->w, x = thumb->ax;
                        Measure(*thumb, width, height, kUnknown, kUnknown, kUnknown, kUnknown, true);
                        Place(*thumb, x, track->ay + offset);
                        thumb->scrollTrackTop = track->ay;
                        thumb->scrollTrackX = std::min(track->ax, thumb->ax);
                        thumb->scrollTrackWidth =
                            std::max(track->ax + track->w, thumb->ax + thumb->w) - thumb->scrollTrackX;
                        thumb->scrollTrackHeight = track->h;
                        thumb->scrollMax = range;
                    }
                }
                for (auto& child : n.kids)
                    FitScrollbars(*child);
            }

        private:
            const UiData& data;
            const UiServices& services;
            std::unordered_map<std::string, std::pair<int, int>> imageSizes;
            struct NameScope {
                NameScope* parent = nullptr;
                const LNode* owner = nullptr;
                std::unordered_map<std::string, const LNode*> names{}, direct{};
            };
            struct ScopeGuard {
                NameScope*& current;
                NameScope* previous;
                ScopeGuard(NameScope*& current, NameScope& next) : current(current), previous(current) {
                    current = &next;
                }
                ~ScopeGuard() { current = previous; }
            };
            NameScope* activeScope = nullptr;

            static std::string ControlName(std::string control) {
                const auto first = control.find_first_not_of(" ('\"\t");
                if (first == std::string::npos)
                    return {};
                const auto last = control.find_last_not_of(" )'\"\t");
                return control.substr(first, last - first + 1);
            }
            const LNode* FindControl(const std::string& name, bool siblingOnly) const {
                if (siblingOnly) {
                    const auto* scope = activeScope ? activeScope->parent : nullptr;
                    if (!scope)
                        return nullptr;
                    if (scope->owner && scope->owner->id == name)
                        return scope->owner;
                    if (const auto it = scope->direct.find(name); it != scope->direct.end())
                        return it->second;
                    // Sibling scope includes descendants of the neighboring controls,
                    // but must not escape to an unrelated factory row or ancestor.
                    if (const auto it = scope->names.find(name); it != scope->names.end())
                        return it->second;
                    return nullptr;
                }
                for (const NameScope* scope = activeScope; scope; scope = scope->parent)
                    if (auto it = scope->names.find(name); it != scope->names.end())
                        return it->second;
                return nullptr;
            }

            void WrapFinal(LNode& n) {
                const float scale = FontScale(n);
                const FontKind font = LabelFont(n);
                int lines = 1;
                float width = 0;
                n.lines.clear();
                if (n.text.empty())
                    return;

                const float wrap = std::max(n.w, n.textWidth) + 0.01f;
                WrapLines(n.text, scale, font, wrap, n.lines);
                (void)lines;
                (void)width;
            }

            void WrapLines(const std::string& text, float scale, FontKind font, float wrapWidth,
                           std::vector<std::string>& out) const {
                const auto measure = [&](const std::string& s) { return Measure(s, scale, font); };
                for (std::string& l : WrapLabelText(text, wrapWidth, measure))
                    out.push_back(std::move(l));
            }

            bool Lookup(const LNode& n, const std::string& name, const Vars* vars, json::Value& out) const {
                if (name.empty())
                    return false;
                if (name[0] == '#') {
                    if (const json::Value* v = n.bag.Find(name)) {
                        out = *v;
                        return true;
                    }
                    if (n.rawChatIndex >= 0 && (name == "#text" || name == "#chat_text") &&
                        data.CollectionValue("chat_text_grid", n.rawChatIndex, "#chat_text", out))
                        return true;
                    // View bindings can read native properties, not only explicitly bound values.
                    if (name == "#index" && n.index >= 0) {
                        out = json::Value(n.index);
                        return true;
                    }
                    if (name == "#collection_name" && !n.collection.empty()) {
                        out = json::Value(n.collection);
                        return true;
                    }
                    if (name == "#visible") {
                        out = json::Value(n.visible);
                        return true;
                    }
                    if (name == "#enabled") {
                        out = json::Value(n.enabled);
                        return true;
                    }
                    if (const auto* value = n.p.Find(name.substr(1)); value && !value->IsNull()) {
                        out = *value;
                        return true;
                    }
                    if (const auto* value = n.src->props.Find(name.substr(1));
                        value && !value->IsNull() &&
                        !(value->IsString() && !value->string.empty() && value->string[0] == '#')) {
                        out = *value;
                        return true;
                    }
                    // A view expression on a collection item can read its model row even
                    // if an explicit binding uses the native "none" update condition.
                    if (n.index >= 0 && !n.collection.empty() &&
                        data.CollectionValue(n.collection, n.index, name, out))
                        return true;
                    return data.Global(name, out);
                }
                if (name[0] == '$' && vars) {
                    auto it = vars->find(name);
                    if (it != vars->end()) {
                        out = it->second;
                        return true;
                    }
                }
                return false;
            }

            json::Value Resolve(const LNode& n, const json::Value& v, const Vars* vars) const {
                if (!v.IsString())
                    return v;
                const std::string& s = v.string;
                if (s.empty())
                    return v;
                if (s[0] == '#' || (s[0] == '$' && s.find_first_of(" ()") == std::string::npos)) {
                    json::Value out;
                    if (Lookup(n, s, vars, out))
                        return out;
                    return s[0] == '#' ? json::Value() : v;
                }
                if (IsExpression(s)) {
                    ExprEnv env;
                    env.binding = [&](const std::string& name, json::Value& out) {
                        return Lookup(n, name, vars, out);
                    };
                    env.variable = [&](const std::string& name, json::Value& out) {
                        return Lookup(n, name, vars, out);
                    };
                    json::Value result;
                    if (EvalExpression(s, env, result))
                        return result;
                    return json::Value();
                }
                return v;
            }

            void ApplyBindings(LNode& n, const std::vector<Collection>& collections, const Vars* vars,
                               bool parentVisible) {
                if (const json::Value* bag = n.src->props.Find("property_bag"); bag && bag->IsObject())
                    for (const auto& member : bag->object)
                        if (!n.bag.Find(member.first))
                            n.bag.Set(member.first, ResolveValue(n, member.second, vars));
                // Visibility-driving and unconditional bindings are evaluated first.
                // This makes conditional reads independent of their declaration order.
                bool hasGated = false;
                for (int pass = 0; pass == 0 || (pass == 1 && hasGated); ++pass) {
                    for (size_t bi = 0; bi < n.src->bindings.size(); ++bi) {
                        const auto& b = n.src->bindings[bi];
                        if (!b.IsObject())
                            continue;
                        // An authored expression is not itself a true boolean. Resolve it
                        // against this instance before deciding whether to skip the binding.
                        if (const auto* ignored = b.Find("ignored")) {
                            const auto flag = ResolveValue(n, *ignored, vars);
                            if ((flag.IsBool() || flag.IsNumber()) && Truthy(flag))
                                continue;
                        }
                        const std::string condition = b.Find("binding_condition")
                                                          ? b.Find("binding_condition")->StringOr("always")
                                                          : "always";
                        if (condition == "none")
                            continue;
                        const bool gated = condition == "visible" || condition == "always_when_visible" ||
                                           condition == "visibility_changed";
                        if (gated)
                            hasGated = true;
                        if (gated != (pass == 1))
                            continue;
                        bool visible = parentVisible;
                        if (gated || condition == "once") {
                            if (const auto* v = n.bag.Find("#visible"))
                                visible = visible && Truthy(*v);
                            else if (const auto* v = n.src->props.Find("visible")) {
                                const auto resolved = Resolve(n, *v, vars);
                                visible = visible && (resolved.IsNull() || Truthy(resolved) ||
                                                      (resolved.IsString() && resolved.string.empty()));
                            }
                        }
                        AnimHost::BindingRec* rec = nullptr;
                        if ((gated || condition == "once") && services.anim) {
                            auto& state = services.anim->bindingRecs;
                            const std::string key = n.instanceKey + "|binding:" + std::to_string(bi);
                            if (state.size() < 131072 || state.contains(key)) {
                                rec = &state[key];
                                if (rec->seen != services.anim->epoch) {
                                    rec->previousVisible =
                                        rec->seen + 1 == services.anim->epoch && rec->visible;
                                    rec->seen = services.anim->epoch;
                                }
                                rec->visible = visible;
                            }
                        }
                        const auto apply = [&](const std::string& target, json::Value value) {
                            if (rec) {
                                rec->value = value;
                                rec->hasValue = true;
                                rec->updated = services.anim->epoch;
                            }
                            n.bag.Set(target, std::move(value));
                        };
                        const auto skip = [&](const std::string& target) {
                            bool blocked = condition == "always_when_visible" && !visible;
                            if (rec) {
                                if (condition == "once")
                                    blocked = rec->hasValue;
                                else if (condition == "visible")
                                    blocked = !visible || (rec->previousVisible && rec->hasValue);
                                else if (condition == "visibility_changed")
                                    blocked = visible == rec->previousVisible && rec->hasValue;
                                if (blocked && rec->hasValue)
                                    n.bag.Set(target, rec->value);
                            } else if (condition == "visible")
                                blocked = !visible;
                            return blocked;
                        };
                        const std::string type =
                            b.Find("binding_type") ? b.Find("binding_type")->StringOr("global") : "global";

                        if (type == "none")
                            continue;
                        if (type == "collection_details") {
                            const auto* name = b.Find("binding_collection_name");
                            const std::string wanted = name ? name->StringOr(n.collection) : n.collection;
                            for (auto it = collections.rbegin(); it != collections.rend(); ++it) {
                                if (it->name != wanted)
                                    continue;
                                const auto* prefix = b.Find("binding_collection_prefix");
                                n.bag.Set("#collection_name", json::Value(it->name));
                                n.bag.Set("#index", json::Value(it->index));
                                n.bag.Set("#collection_prefix", prefix ? *prefix : json::Value(""));
                                break;
                            }
                            continue;
                        }
                        if (type == "view") {
                            const json::Value* expr = b.Find("source_property_name");
                            const json::Value* target = b.Find("target_property_name");
                            if (!expr || !expr->IsString() || !target || !target->IsString())
                                continue;
                            if (skip(target->string))
                                continue;
                            const LNode* source = &n;
                            if (const json::Value* sc = b.Find("source_control_name");
                                sc && sc->IsString() && !sc->string.empty()) {

                                const std::string control = ControlName(sc->string);
                                if (control != n.id) {
                                    source =
                                        FindControl(control, b.Find("resolve_sibling_scope") &&
                                                                 Truthy(*b.Find("resolve_sibling_scope")));
                                    if (!source) {
                                        // A missing cross-control source must not expose the default visible label.
                                        // The deferred binding pass can restore visibility once its source exists.
                                        if (target->string == "#visible")
                                            n.bag.Set("#visible", json::Value(false));
                                        continue;
                                    }
                                }
                            }
                            json::Value result;
                            std::string text = expr->string;
                            if (!IsExpression(text) && !text.empty() && text[0] == '#') {
                                if (!Lookup(*source, text, vars, result))
                                    continue;
                            } else if (!IsExpression(text) && !text.empty() && text[0] == '$') {
                                if (!Lookup(*source, text, vars, result))
                                    continue;
                            } else {
                                ExprEnv env;
                                env.binding = [&](const std::string& name, json::Value& out) {
                                    return Lookup(*source, name, vars, out);
                                };
                                env.variable = [&](const std::string& name, json::Value& out) {
                                    return Lookup(*source, name, vars, out);
                                };
                                if (!EvalExpression(text, env, result))
                                    continue;
                            }

                            if (result.IsString() && result.string.size() > 1 && result.string[0] == '#' &&
                                result.string != target->string)
                                if (const json::Value* named = n.bag.Find(result.string))
                                    result = *named;
                            apply(target->string, std::move(result));
                            continue;
                        }
                        const json::Value* nameJson = b.Find("binding_name");
                        if (!nameJson || !nameJson->IsString())
                            continue;
                        const std::string name = nameJson->string;
                        std::string target = name;
                        if (const json::Value* o = b.Find("binding_name_override"); o && o->IsString())
                            target = o->string;
                        if (skip(target))
                            continue;
                        json::Value value;
                        bool have = false;

                        int row = -1;
                        std::string rowCollection;
                        if (type == "collection") {
                            const json::Value* c = b.Find("binding_collection_name");
                            rowCollection = c && c->IsString() ? c->string : std::string();
                            for (size_t i = collections.size(); i-- > 0;)
                                if (collections[i].name == rowCollection) {
                                    row = collections[i].index;
                                    break;
                                }
                        }
                        if (IsExpression(name)) {

                            ExprEnv env;
                            env.binding = [&](const std::string& nm, json::Value& out) {
                                if (row >= 0 && data.CollectionValue(rowCollection, row, nm, out))
                                    return true;
                                return Lookup(n, nm, vars, out);
                            };
                            env.variable = [&](const std::string& nm, json::Value& out) {
                                return Lookup(n, nm, vars, out);
                            };
                            have = EvalExpression(name, env, value);

                            if (have && value.IsString() && value.string.size() > 1 &&
                                value.string[0] == '#') {
                                const std::string named = value.string;
                                have = row >= 0 ? data.CollectionValue(rowCollection, row, named, value)
                                                : data.Global(named, value);
                            }
                        } else if (type == "collection") {
                            const json::Value* c = b.Find("binding_collection_name");
                            const std::string collection = c && c->IsString() ? c->string : std::string();
                            for (size_t i = collections.size(); i-- > 0;)
                                if (collections[i].name == collection) {
                                    have =
                                        data.CollectionValue(collection, collections[i].index, name, value);
                                    break;
                                }
                        } else {
                            have = data.Global(name, value);
                        }
                        if (have)
                            apply(target, std::move(value));
                        else if (target == "#visible")
                            n.bag.Set(target, json::Value(false));
                    }
                }
            }

            json::Value ResolveValue(const LNode& n, const json::Value& v, const Vars* vars) const {
                if (v.IsArray()) {
                    auto out = json::Value::MakeArray();
                    out.array.reserve(v.array.size());
                    for (const auto& element : v.array)
                        out.array.push_back(ResolveValue(n, element, vars));
                    return out;
                }
                return Resolve(n, v, vars);
            }
            static bool Dynamic(const json::Value& v) {
                if (v.IsString())
                    return !v.string.empty() &&
                           (v.string[0] == '#' || v.string[0] == '$' || IsExpression(v.string));
                if (v.IsArray())
                    return std::ranges::any_of(v.array, [](const auto& e) { return Dynamic(e); });
                return false;
            }
            void ResolveProps(LNode& n, const Vars* vars, bool dynamicOnly = false) {
                if (!dynamicOnly)
                    n.p.object.reserve(n.src->props.object.size());
                for (const auto& [key, v] : n.src->props.object) {
                    if (key == "controls" || key == "bindings")
                        continue;
                    // On the second dependency pass only dynamic properties need refreshing.
                    const bool dynamic = Dynamic(v);
                    if (dynamicOnly && !dynamic)
                        continue;
                    auto resolved = dynamic ? ResolveValue(n, v, vars) : v;
                    if (dynamicOnly)
                        n.p.Set(key, std::move(resolved));
                    else
                        n.p.object.emplace_back(key, std::move(resolved));
                }
                // A view/collection binding may supply a property absent from the original JSON.
                for (const auto& [key, value] : n.bag.object) {
                    if (key.size() < 2 || key[0] != '#' || value.IsNull())
                        continue;
                    const std::string prop = key.substr(1);
                    // #text is also used as a scratch binding by chat cards. Do not
                    // overwrite an explicitly different bound text expression.
                    if (prop == "text") {
                        const auto* declared = n.src->props.Find("text");
                        if (declared && declared->IsString() && declared->string != "#text" &&
                            Dynamic(*declared))
                            continue;
                    }
                    if (prop == "texture" || prop == "texture_file_system" || prop == "uv" ||
                        prop == "uv_size" || prop == "color" || prop == "size" || prop == "max_size" ||
                        prop == "min_size" || prop == "enabled" || prop == "keep_ratio" || prop == "fill" ||
                        prop == "grayscale" || prop == "bilinear" || prop == "allow_debug_missing_texture" ||
                        prop == "text" || prop == "layer" || prop == "visible" || prop == "anchor_from" ||
                        prop == "anchor_to" || prop == "clip_ratio" || prop == "font_scale_factor" ||
                        prop == "font_size" || prop == "text_alignment" || prop == "shadow" ||
                        prop == "line_padding" || prop == "locked_color" || prop == "locked_alpha")
                        n.p.Set(prop, value);
                }
            }

            std::string ResolveText(LNode& n, const Vars* vars) {
                const json::Value* t = n.p.Find("text");
                std::string text;
                if (t && t->IsString())
                    text = t->string;
                else if (t && t->IsNumber())
                    text = t->Dump();
                if (!t || t->IsNull()) {
                    json::Value b;

                    if (Lookup(n, "#text", vars, b))
                        text = b.IsString() ? b.string : (b.IsNull() ? std::string() : b.Dump());
                }
                if (n.Bool("localize", true) && services.localize && !text.empty() && !text.contains(' ') &&
                    text.contains('.'))
                    text = services.localize(text);
                return text;
            }

            void RunAnimation(const std::string& ref, const std::string& ns, const std::string& key, LNode* n,
                              std::unordered_map<std::string, json::Value>& out, const Vars* vars = nullptr,
                              const json::Value* inlineHead = nullptr) {
                AnimHost* host = services.anim;
                if (!host || (!inlineHead && (!services.animDef || ref.empty())))
                    return;
                struct Step {
                    json::Value def;
                    double duration = 0;
                    std::shared_ptr<const AsepriteAnimation> sprite;
                };
                std::vector<Step> chain;
                std::unordered_map<std::string, size_t> visited;
                size_t loopStart = SIZE_MAX;
                std::string cur = ref, currentNs = ns;
                json::Value inlineDef = inlineHead ? *inlineHead : json::Value();
                while ((!cur.empty() || inlineDef.IsObject()) && chain.size() < 64) {
                    if (!cur.empty()) {
                        const auto hit = visited.find(cur);
                        if (hit != visited.end()) {
                            loopStart = hit->second;
                            break;
                        }
                        visited[cur] = chain.size();
                    }
                    json::Value def = inlineDef.IsObject() ? std::move(inlineDef)
                                      : services.animDef   ? services.animDef(cur, currentNs)
                                                           : json::Value();
                    inlineDef = {};
                    if (vars)
                        def = Substitute(def, *vars);
                    if (!def.IsObject())
                        break;
                    Step s;
                    const std::string type = def.Find("anim_type") ? def.Find("anim_type")->StringOr("") : "";
                    if (type.empty())
                        break;
                    s.duration = std::clamp(def.Find("duration") ? def.Find("duration")->NumberOr(0) : 0.0,
                                            0.0, 86400.0);
                    if (type == "aseprite_flip_book" && n && services.textureAnimation) {
                        s.sprite = services.textureAnimation(n->Str("texture"));
                        if (s.sprite)
                            s.duration = s.sprite->duration;
                    } else if (type == "flip_book" && s.duration <= 0) {
                        const double fps =
                            std::clamp(def.Find("fps") ? def.Find("fps")->NumberOr(1) : 1.0, 0.01, 1000.0);
                        const double frames =
                            std::clamp(def.Find("frame_count") ? def.Find("frame_count")->NumberOr(1) : 1.0,
                                       1.0, 16384.0);
                        s.duration = frames / fps;
                    }
                    if ((type == "flip_book" || type == "aseprite_flip_book") && def.Find("reversible") &&
                        Truthy(*def.Find("reversible")))
                        s.duration *= 2;
                    if (const auto dot = cur.find('.'); dot != std::string::npos)
                        currentNs =
                            cur.substr(cur.starts_with('@') ? 1 : 0, dot - (cur.starts_with('@') ? 1 : 0));
                    const auto* next = def.Find("next");
                    cur = next && next->IsString() ? next->string : std::string();
                    if (next && next->IsObject())
                        inlineDef = *next;
                    const bool loop = (type == "aseprite_flip_book" || type == "flip_book") &&
                                      (!def.Find("looping") || Truthy(*def.Find("looping")));
                    if (cur.empty() && !inlineDef.IsObject() && loop && s.duration > 0)
                        loopStart = chain.size();
                    s.def = std::move(def);
                    chain.push_back(std::move(s));
                }
                if (chain.empty())
                    return;
                auto& rec = host->recs[key];
                if (rec.seen == 0 || rec.step >= chain.size()) {
                    rec = AnimHost::Rec{};
                    rec.start = rec.lastTick = rec.activation =
                        host->now - (n ? std::max(0.0, n->initialAnimationAge) : 0.0);
                }
                rec.seen = host->epoch;
                if (n)
                    rec.ownerKey = n->instanceKey;
                double delta = std::max(0.0, host->now - rec.lastTick);
                rec.lastTick = host->now;
                auto eventSerial = [&](const std::string& name) -> uint64_t {
                    const auto it = host->eventSerials.find(name);
                    return it == host->eventSerials.end() ? 0 : it->second;
                };
                auto str = [](const json::Value& v, const char* field) {
                    const auto* x = v.Find(field);
                    return x ? x->StringOr("") : std::string();
                };
                const auto& head = chain.front().def;
                const auto& activeDef = chain[rec.step].def;
                const std::string resetName = n ? n->Str("animation_reset_name") : std::string();
                const auto reset =
                    std::max(eventSerial(resetName), std::max(eventSerial(str(head, "animation_reset_name")),
                                                              eventSerial(str(activeDef, "reset_event"))));
                if (reset > rec.resetSerial &&
                    (!head.Find("resettable") || Truthy(*head.Find("resettable")))) {
                    rec.resetSerial = reset;
                    rec.step = 0;
                    rec.stepElapsed = 0;
                    rec.started = rec.finished = false;
                    rec.written.clear();
                    rec.initial.clear();
                    rec.destroyName.clear();
                    rec.activation = host->now;
                    delta = 0;
                }
                // Repeated play events can restart a completed head. An event with the
                // same timestamp still has its own serial (e.g. two button presses).
                const std::string headPlay = str(head, "play_event");
                const auto play = eventSerial(headPlay);
                if (rec.started && play > rec.playSerial &&
                    (!head.Find("resettable") || Truthy(*head.Find("resettable")))) {
                    rec.step = 0;
                    rec.stepElapsed = 0;
                    rec.started = rec.finished = false;
                    rec.written.clear();
                    rec.initial.clear();
                    rec.activation = host->now;
                    delta = 0;
                    rec.transitionEvent.clear();
                }
                auto currentOf = [&](const std::string& type) -> json::Value {
                    if (const auto it = rec.written.find(type); it != rec.written.end())
                        return it->second;
                    if (n) {
                        const auto* v = n->Get(type == "clip" ? "clip_ratio" : type.c_str());
                        if (v && (v->IsArray() || v->IsNumber()))
                            return *v;
                    }
                    if (type == "alpha")
                        return json::Value(1.0);
                    if (type == "clip")
                        return json::Value(0.0);
                    auto z = json::Value::MakeArray();
                    const size_t count = type == "color" ? 4 : 2;
                    for (size_t i = 0; i < count; ++i)
                        z.Push(json::Value(type == "color" ? 1.0 : 0.0));
                    return z;
                };
                for (int transitions = 0; !rec.finished && transitions < 64; ++transitions) {
                    const auto& step = chain[rec.step];
                    const auto& def = step.def;
                    const std::string type = str(def, "anim_type");
                    const std::string gate = str(def, "play_event");
                    if (!rec.started) {
                        if (!gate.empty()) {
                            const uint64_t serial = eventSerial(gate);
                            if (serial <= rec.playSerial)
                                break;
                            const double eventTime = host->events.at(gate);
                            // Initial screen entry may have been dispatched before the
                            // first evaluation; later chain links cannot use stale events.
                            if (rec.step != 0 && eventTime < rec.activation)
                                break;
                            rec.playSerial = serial;
                            if (gate.starts_with("screen.")) {
                                rec.transitionEvent = gate;
                                // A screen event owns one finite traversal of its chain, not
                                // unrelated decorative loops or a later event-gated step.
                                double duration = 0;
                                for (size_t i = rec.step; i < chain.size(); ++i) {
                                    if (i != rec.step && !str(chain[i].def, "play_event").empty())
                                        break;
                                    duration += chain[i].duration;
                                }
                                rec.transitionUntil = eventTime + duration;
                            }
                            delta = std::min(delta, std::max(0.0, host->now - eventTime));
                        }
                        rec.started = true;
                        rec.initial.clear();
                        rec.initial[type] = currentOf(type);
                        const auto startEvent = str(def, "start_event");
                        if (!startEvent.empty())
                            host->Fire(startEvent);
                    }
                    const double d = step.duration;
                    const double elapsed = std::min(d, rec.stepElapsed + delta);
                    double sample = elapsed;
                    if ((type == "flip_book" || type == "aseprite_flip_book") && def.Find("reversible") &&
                        Truthy(*def.Find("reversible")) && d > 0)
                        sample = elapsed <= d / 2 ? elapsed : d - elapsed;
                    if (type == "aseprite_flip_book" && step.sprite) {
                        if (const auto* frame = step.sprite->Sample(sample, false)) {
                            auto uv = json::Value::MakeArray();
                            uv.Push(json::Value(frame->x));
                            uv.Push(json::Value(frame->y));
                            rec.written["uv"] = std::move(uv);
                            if (n && !n->Get("uv_size")) {
                                auto size = json::Value::MakeArray();
                                size.Push(json::Value(frame->w));
                                size.Push(json::Value(frame->h));
                                rec.written["uv_size"] = std::move(size);
                            }
                        }
                    } else if (type == "flip_book") {
                        const double fps =
                            std::clamp(def.Find("fps") ? def.Find("fps")->NumberOr(1) : 1.0, 0.01, 1000.0);
                        const int frames = static_cast<int>(
                            std::clamp(def.Find("frame_count") ? def.Find("frame_count")->NumberOr(1) : 1.0,
                                       1.0, 16384.0));
                        const int frame = static_cast<int>(
                            std::clamp(std::floor(sample * fps), 0.0, static_cast<double>(frames - 1)));
                        double ix = 0, iy = 0, sx = 0, sy = 0;
                        if (const auto* uv = def.Find("initial_uv");
                            uv && uv->IsArray() && uv->array.size() >= 2) {
                            ix = uv->array[0].NumberOr(0);
                            iy = uv->array[1].NumberOr(0);
                        }
                        if (const auto* fs = def.Find("frame_step");
                            fs && fs->IsArray() && fs->array.size() >= 2) {
                            sx = fs->array[0].NumberOr(0);
                            sy = fs->array[1].NumberOr(0);
                        } else if (const auto* fs = def.Find("frame_step"); fs && fs->IsNumber()) {
                            if (str(def, "orientation") == "vertical")
                                sy = fs->number;
                            else
                                sx = fs->number;
                        } else if (n) {
                            const auto* uv = n->Get("uv_size");
                            if (uv && uv->IsArray() && uv->array.size() >= 2) {
                                if (str(def, "orientation") == "vertical")
                                    sy = uv->array[1].NumberOr(0);
                                else
                                    sx = uv->array[0].NumberOr(0);
                            }
                        }
                        auto uv = json::Value::MakeArray();
                        uv.Push(json::Value(ix + sx * frame));
                        uv.Push(json::Value(iy + sy * frame));
                        rec.written["uv"] = std::move(uv);
                    } else if (type == "alpha" || type == "offset" || type == "size" || type == "uv" ||
                               type == "color" || type == "clip") {
                        const auto *from = def.Find("from"), *to = def.Find("to");
                        const auto a = from ? *from : rec.initial[type];
                        const auto b = to ? *to : a;
                        auto value = elapsed >= d
                                         ? b
                                         : LerpJson(a, b, Ease(str(def, "easing"), d > 0 ? elapsed / d : 1));
                        if (type == "alpha" && value.IsNumber() && def.Find("scale_from_starting_alpha") &&
                            Truthy(*def.Find("scale_from_starting_alpha")))
                            value.number *= n ? n->Num("alpha", 1) : 1;
                        rec.written[type] = std::move(value);
                    }
                    if (elapsed < d) {
                        rec.stepElapsed = elapsed;
                        host->animating = true;
                        // A wait may precede an alpha/size/offset/clip animation. Record
                        // that finite transition on its owner, not on unrelated controls.
                        // Decorative flipbooks/loops must not postpone form validation forever.
                        if (n && (loopStart == SIZE_MAX || rec.step < loopStart)) {
                            const size_t limit = std::min(chain.size(), loopStart);
                            for (size_t j = rec.step; j < limit; ++j) {
                                const auto& pending = chain[j].def;
                                if (j != rec.step && !str(pending, "play_event").empty())
                                    break;
                                const auto property = str(pending, "anim_type");
                                if (property == "alpha" || property == "size" || property == "offset" ||
                                    property == "clip") {
                                    n->layoutAnimationPending = true;
                                    break;
                                }
                            }
                        }
                        break;
                    }
                    delta = std::max(0.0, delta - (d - rec.stepElapsed));
                    const auto end = str(def, "end_event");
                    if (!end.empty())
                        host->Fire(end);
                    const auto* destroy = def.Find("destroy_at_end");
                    if (destroy && n) {
                        const std::string name =
                            destroy->IsBool() && destroy->boolean ? n->id : destroy->StringOr("");
                        // Native destroy_at_end identifies an ancestor, not all rows
                        // that happen to use the same template name.
                        for (const auto* scope = activeScope; !name.empty() && scope; scope = scope->parent) {
                            if (scope->owner && scope->owner->id == name) {
                                rec.destroyName = scope->owner->instanceKey;
                                break;
                            }
                        }
                        if (!rec.destroyName.empty()) {
                            host->destroyed.insert(rec.destroyName);
                            rec.finished = true;
                            host->animating = true;
                            break;
                        }
                    }
                    if (rec.step + 1 < chain.size())
                        ++rec.step;
                    else if (loopStart != SIZE_MAX) {
                        if (loopStart == rec.step && d > 0) {
                            delta = std::fmod(delta, d);
                            rec.stepElapsed = 0;
                            rec.activation = host->now - delta;
                            continue; // A running loop does not require a new play event.
                        }
                        rec.step = loopStart;
                    } else {
                        rec.finished = true;
                        if (def.Find("reset_on_end") && Truthy(*def.Find("reset_on_end")))
                            rec.written.clear();
                        break;
                    }
                    rec.stepElapsed = 0;
                    rec.started = false;
                    rec.activation = host->now - delta;
                    if (transitions == 63)
                        host->animating = true;
                }
                for (const auto& [prop, value] : rec.written)
                    out.insert_or_assign(prop, value);
            }

            void ApplyAnimations(LNode& n, const std::string& instanceKey, const Vars* vars) {
                if (!services.anim || !n.src)
                    return;
                std::unordered_set<std::string> seen;
                std::unordered_map<std::string, json::Value> out;
                std::unordered_map<std::string, uint64_t> priorities;
                auto run = [&](const json::Value& v, const std::string& slot) {
                    std::string key;
                    std::unordered_map<std::string, json::Value> changes;
                    if (v.IsString() && v.string.starts_with('@') && seen.insert(v.string).second) {
                        key = instanceKey + "|" + v.string;
                        RunAnimation(v.string, n.src->ns, key, &n, changes, vars);
                    } else if (v.IsObject() && v.Find("anim_type")) {
                        key = instanceKey + "|inline:" + slot;
                        RunAnimation("", n.src->ns, key, &n, changes, vars, &v);
                    }
                    if (key.empty())
                        return;
                    const auto rec = services.anim->recs.find(key);
                    const auto serial = rec == services.anim->recs.end() ? 0 : rec->second.playSerial;
                    for (auto& [prop, value] : changes) {
                        if (serial < priorities[prop])
                            continue;
                        priorities[prop] = serial;
                        out.insert_or_assign(prop, std::move(value));
                    }
                };
                if (const auto* list = n.Get("anims"); list && list->IsArray())
                    for (size_t i = 0; i < list->array.size(); ++i)
                        run(list->array[i], "anims:" + std::to_string(i));
                for (const char* key : {"alpha", "offset", "size", "uv", "color", "clip_ratio"})
                    if (const auto* v = n.Get(key))
                        run(*v, key);
                for (auto& [type, value] : out) {
                    if (type == "clip") {
                        if (value.IsNumber())
                            n.bag.Set("#clip_ratio", value);
                    } else
                        n.p.Set(type, value);
                }
            }

            std::string AnimKey(const LNode& n) const { return n.instanceKey.empty() ? n.id : n.instanceKey; }

            float AnimatedAlpha(const std::string& reference, std::string_view path) const {
                json::Value v;
                if (IsHudTextBackdrop(reference, path) && data.Global("#hud_text_background_alpha", v) &&
                    v.IsNumber())
                    return static_cast<float>(v.number);
                if (reference.contains("chat") && data.Global("#chat_alpha", v) && v.IsNumber())
                    return static_cast<float>(v.number);
                if (HasPersistentHudTextBackdrop(reference) || HasPersistentHudTextBackdrop(path))
                    return 1.0f;
                if (reference.contains("item_name") && data.Global("#item_name_alpha", v) && v.IsNumber())
                    return static_cast<float>(v.number);
                if (reference.contains("actionbar") && data.Global("#actionbar_alpha", v) && v.IsNumber())
                    return static_cast<float>(v.number);
                if (reference.contains("title") && data.Global("#title_alpha", v) && v.IsNumber())
                    return static_cast<float>(v.number);
                return 1.0f;
            }

            void GridDimensions(const LNode& n, int& cols, int& rows) const {
                cols = rows = 1;
                const auto dimension = [](const json::Value& v) {
                    const double n = v.NumberOr(1);
                    return std::isfinite(n) ? static_cast<int>(std::clamp(n, 1.0, 16384.0)) : 1;
                };
                if (const json::Value* d = n.Get("grid_dimensions");
                    d && d->IsArray() && d->array.size() >= 2) {
                    cols = dimension(d->array[0]);
                    rows = dimension(d->array[1]);
                }
                if (const json::Value* b = n.Get("grid_dimension_binding"); b) {
                    json::Value v;
                    if (b->IsArray())
                        v = *b;
                    else if (b->IsString())
                        data.Global(b->string, v);
                    if (v.IsArray() && v.array.size() >= 2) {
                        cols = dimension(v.array[0]);
                        rows = dimension(v.array[1]);
                    }
                }
                if (cols < 1)
                    cols = 1;
                if (rows < 1)
                    rows = 1;
            }

            static bool StackVertical(const LNode& n) {
                const json::Value* o = n.Get("orientation");
                return !(o && o->IsString() && o->string == "horizontal");
            }

            void SizeSpecs(LNode& n, Dim& w, Dim& h) const {
                const json::Value* size = n.Get("size");
                if (size && size->IsArray() && size->array.size() >= 2) {
                    w = ParseDim(size->array[0]);
                    h = ParseDim(size->array[1]);
                } else if (size && size->IsString()) {
                    w = h = ParseDim(*size);
                }
                const bool fill = n.Bool("fill", false);
                if (w.empty() || h.empty()) {
                    Term hundred{Term::Pct, 100, 1};
                    Term def{Term::Default, 0, 1};

                    const bool intrinsic = n.type == "label";
                    (void)fill;
                    if (n.type == "grid")
                        hundred.kind = Term::PctChildren;
                    if (w.empty())
                        w.push_back(intrinsic ? def : hundred);
                    if (h.empty())
                        h.push_back(intrinsic ? def : hundred);

                    if (n.type == "stack_panel" && !size) {
                        Dim& main = StackVertical(n) ? h : w;
                        main = {Term{Term::PctChildren, 100, 1}};
                    }
                }
            }

            void Intrinsic(LNode& n, float pw, const Dim& wd, float& iw, float& ih) {
                if (n.type == "label") {
                    float scale = FontScale(n);
                    const FontKind font = LabelFont(n);

                    const std::string& plain = n.text;
                    float wrap = kUnknown;
                    DimContext c;
                    c.parent = pw;
                    float fixed = kUnknown;
                    if (!wd.empty() && !UsesKind(wd, Term::Default) && !UsesKind(wd, Term::PctChildren) &&
                        !UsesKind(wd, Term::PctChildrenMax) && !UsesKind(wd, Term::PctSibling)) {
                        float t = kUnknown;
                        if (EvalDim(wd, c, t))
                            fixed = t;
                    }
                    if (Known(fixed))
                        wrap = fixed;
                    float maxW = kUnknown;
                    if (const json::Value* m = n.Get("max_size"); m && m->IsArray() && m->array.size() >= 2) {
                        float t = kUnknown;
                        Dim md = ParseDim(m->array[0]);
                        DimContext mc;
                        mc.parent = pw;
                        if (!md.empty() && !UsesKind(md, Term::Default) && EvalDim(md, mc, t) && t > 0)
                            maxW = t;
                    }
                    if (!Known(wrap) && Known(maxW))
                        wrap = maxW;
                    const float line = LineHeight(scale, font);
                    int lines = 1;
                    float width = 0;
                    std::string measured = plain;
                    while (!measured.empty() && (measured.back() == ' ' || measured.back() == '\t'))
                        measured.pop_back();
                    LayoutText(measured, scale, font, wrap, lines, width);
                    iw = LabelDefaultWidth(width, font == FontKind::Bitmap);
                    ih = static_cast<float>(lines) * line +
                         (lines - 1) * static_cast<float>(n.Num("line_padding", 0));
                    n.textLines = lines;
                    n.textWidth = width;
                    return;
                }
                if (n.type == "image") {
                    int tw = 0, th = 0;
                    const std::string tex = n.Str("texture");
                    if (!tex.empty()) {
                        const auto it = imageSizes.find(tex);
                        if (it != imageSizes.end()) {
                            tw = it->second.first;
                            th = it->second.second;
                        } else {
                            if (!((services.textureBaseSize && services.textureBaseSize(tex, tw, th)) ||
                                  (services.textureSize && services.textureSize(tex, tw, th))))
                                tw = th = 0;
                            if (imageSizes.size() < 4096)
                                imageSizes.emplace(tex, std::pair{tw, th});
                        }
                        if (tw > 0 && th > 0) {
                            iw = static_cast<float>(tw);
                            ih = static_cast<float>(th);
                        }
                    }
                    if (const auto* base = n.Get("base_size");
                        base && base->IsArray() && base->array.size() == 2) {
                        const float bw = static_cast<float>(base->array[0].NumberOr(0));
                        const float bh = static_cast<float>(base->array[1].NumberOr(0));
                        if (bw > 0 && bh > 0 && std::isfinite(bw) && std::isfinite(bh)) {
                            iw = bw;
                            ih = bh;
                        }
                    }
                }
            }

            float FontScale(const LNode& n) const {
                float scale = static_cast<float>(n.Num("font_scale_factor", 1.0));
                const std::string size = n.Str("font_size", "normal");
                if (size == "small")
                    scale *= 0.5f;
                else if (size == "large")
                    scale *= 2.0f;
                else if (size == "extra_large")
                    scale *= 4.0f;
                return scale;
            }

            FontKind LabelFont(const LNode& n) const {
                return TenFont::Resolve(ParseFontKind(n.Str("font_type")));
            }

            struct WidthKey {
                std::string text;
                uint32_t scale;
                FontKind font;
                bool operator==(const WidthKey&) const = default;
            };
            struct WidthHash {
                size_t operator()(const WidthKey& key) const {
                    return std::hash<std::string>{}(key.text) ^
                           (static_cast<size_t>(key.scale) * 0x9e3779b9u) ^ static_cast<size_t>(key.font);
                }
            };
            mutable std::unordered_map<WidthKey, float, WidthHash> widths;
            float Measure(const std::string& text, float scale, FontKind font) const {
                if (!services.textWidth)
                    return 6.0f * static_cast<float>(text.size()) * scale;
                if (text.size() > 256 || widths.size() >= 4096)
                    return services.textWidth(text, scale, font);
                WidthKey key{text, std::bit_cast<uint32_t>(scale), font};
                if (const auto it = widths.find(key); it != widths.end())
                    return it->second;
                const float result = services.textWidth(text, scale, font);
                widths.emplace(std::move(key), result);
                return result;
            }

            float LineHeight(float scale, FontKind font) const {
                if (services.lineHeight)
                    return services.lineHeight(scale, font);
                return 9.0f * scale;
            }

            void LayoutText(const std::string& text, float scale, FontKind font, float wrapWidth, int& lines,
                            float& width) const {
                lines = 1;
                width = 0;
                if (text.empty())
                    return;
                const auto measure = [&](const std::string& s) { return Measure(s, scale, font); };
                const std::vector<std::string> wrapped =
                    WrapLabelText(text, Known(wrapWidth) && wrapWidth > 0 ? wrapWidth : 0.0f, measure);
                lines = std::max<int>(1, static_cast<int>(wrapped.size()));
                for (const std::string& l : wrapped)
                    width = std::max(width, measure(l));
            }

            void ClampSize(const LNode& n, float pw, float ph, float& w, float& h, int onlyAxis = -1) const {
                auto limit = [&](const char* key, bool isMax) {
                    const json::Value* v = n.Get(key);
                    if (!v || !v->IsArray() || v->array.size() < 2)
                        return;
                    for (int axis = 0; axis < 2; axis++) {
                        if (onlyAxis >= 0 && axis != onlyAxis)
                            continue;
                        if (!Known(axis == 0 ? w : h))
                            continue;
                        const json::Value& e = v->array[static_cast<size_t>(axis)];
                        if (e.IsString() && e.string == "default")
                            continue;
                        // Numeric zero is the unset maximum sentinel used by pack
                        // templates. Preserve explicit zero-valued sizing expressions.
                        if (isMax && ((e.IsNumber() && e.number == 0) ||
                                      (e.IsString() && (e.string == "0" || e.string == "0px"))))
                            continue;
                        const Dim d = ParseDim(e);
                        if (d.empty())
                            continue;
                        DimContext c;
                        c.parent = axis == 0 ? pw : ph;
                        c.parentX = w;
                        c.parentY = h;
                        c.children = c.childrenMax = c.sibling = kUnknown;
                        float value = 0;
                        if (!EvalDim(d, c, value))
                            continue;

                        if (!std::isfinite(value))
                            continue;
                        value = std::max(0.0f, value);
                        float& target = axis == 0 ? w : h;
                        target = isMax ? std::min(target, value) : std::max(target, value);
                    }
                };
                limit("max_size", true);
                limit("min_size", false);
            }

            void MeasureChildren(LNode& n, std::vector<LNode*>& live, float w, float h, bool isStack,
                                 bool vertical, bool isGrid) {
                std::vector<LNode*> fixed, fills;
                fixed.reserve(live.size());
                for (LNode* k : live) {
                    if (isStack) {
                        Dim kw, kh;
                        SizeSpecs(*k, kw, kh);
                        if (UsesKind(vertical ? kh : kw, Term::Fill)) {
                            fills.push_back(k);
                            continue;
                        }
                    }
                    Measure(*k, w, h, kUnknown, kUnknown, kUnknown, kUnknown);
                    fixed.push_back(k);
                }
                float maxW = 0, maxH = 0;
                bool anySibling = false;
                for (LNode* k : fixed) {
                    if (!k->needSibW)
                        maxW = std::max(maxW, k->w);
                    if (!k->needSibH)
                        maxH = std::max(maxH, k->h);
                    anySibling |= k->needSibW || k->needSibH;
                }
                if (anySibling) {
                    for (LNode* k : fixed)
                        if (k->needSibW || k->needSibH)
                            Measure(*k, w, h, kUnknown, kUnknown, k->needSibW ? maxW : kUnknown,
                                    k->needSibH ? maxH : kUnknown);
                }
                if (!fills.empty()) {
                    float used = 0;
                    for (LNode* k : fixed)
                        used += vertical ? k->h : k->w;
                    const float total = vertical ? h : w;
                    const float share =
                        Known(total) ? std::max(0.0f, total - used) / static_cast<float>(fills.size()) : 0.0f;
                    for (LNode* k : fills)
                        Measure(*k, w, h, vertical ? kUnknown : share, vertical ? share : kUnknown, maxW,
                                maxH);
                }
                (void)n;
                (void)isGrid;
            }

            bool KnownAtFirst(const Dim& d, float parent, float fill, float sib, float intrinsic) const {
                DimContext c;
                c.parent = parent;
                c.fill = fill;
                c.sibling = sib;
                c.intrinsic = intrinsic;
                float v = 0;
                return EvalDim(d, c, v);
            }

            void GridShape(const LNode& n, const std::vector<LNode*>& live, float width, float height,
                           int& cols, int& rows) const {
                GridDimensions(n, cols, rows);
                const std::string rescale = n.Str("grid_rescaling_type");
                if ((rescale != "horizontal" && rescale != "vertical") || live.empty())
                    return;
                float itemW = 0, itemH = 0;
                for (const LNode* k : live) {
                    itemW = std::max(itemW, k->w);
                    itemH = std::max(itemH, k->h);
                }
                const int items = static_cast<int>(live.size());
                if (rescale == "horizontal") {
                    if (itemW > 0 && Known(width) && width > 0)
                        cols = std::max(1, static_cast<int>(std::clamp(std::floor((width + 0.01f) / itemW),
                                                                       1.0f, 16384.0f)));
                    rows = (items + cols - 1) / cols;
                } else {
                    if (itemH > 0 && Known(height) && height > 0)
                        rows = std::max(1, static_cast<int>(std::clamp(std::floor((height + 0.01f) / itemH),
                                                                       1.0f, 16384.0f)));
                    cols = (items + rows - 1) / rows;
                }
                cols = std::max(cols, 1);
                rows = std::max(rows, 1);
            }

            static bool GridCell(const LNode& grid, const LNode& child, size_t index, int cols, int rows,
                                 size_t& col, size_t& row) {
                if (const auto* p = child.Get("grid_position"); p && p->IsArray() && p->array.size() >= 2) {
                    const double r = p->array[0].NumberOr(-1), c = p->array[1].NumberOr(-1);
                    if (r < 0 || c < 0 || r >= rows || c >= cols || !std::isfinite(r) || !std::isfinite(c))
                        return false;
                    row = static_cast<size_t>(r);
                    col = static_cast<size_t>(c);
                } else if (grid.Str("grid_fill_direction") == "vertical") {
                    row = index % static_cast<size_t>(rows);
                    col = index / static_cast<size_t>(rows);
                } else {
                    col = index % static_cast<size_t>(cols);
                    row = index / static_cast<size_t>(cols);
                }
                return col < static_cast<size_t>(cols) && row < static_cast<size_t>(rows);
            }

            void GridMetrics(LNode& n, const std::vector<LNode*>& live, float availW, float availH,
                             std::vector<float>& colWidth, std::vector<float>& rowHeight) const {
                int cols = 1, rows = 1;
                GridShape(n, live, availW, availH, cols, rows);
                colWidth.assign(static_cast<size_t>(cols), 0);
                rowHeight.assign(static_cast<size_t>(rows), 0);
                float cellW = 0, cellH = 0;
                bool hasPositioned = false;
                for (size_t i = 0; i < live.size(); ++i) {
                    size_t c, r;
                    if (!GridCell(n, *live[i], i, cols, rows, c, r))
                        continue;
                    cellW = std::max(cellW, live[i]->w);
                    cellH = std::max(cellH, live[i]->h);
                    colWidth[c] = std::max(colWidth[c], live[i]->w);
                    rowHeight[r] = std::max(rowHeight[r], live[i]->h);
                    hasPositioned |= live[i]->Get("grid_position") != nullptr;
                }
                // Preserve empty cells before explicitly positioned controls in a sparse grid.
                if (hasPositioned) {
                    for (float& w : colWidth)
                        if (w == 0)
                            w = cellW;
                    for (float& h : rowHeight)
                        if (h == 0)
                            h = cellH;
                }
            }

            void GridExtent(LNode& n, std::vector<LNode*>& live, float availW, float availH, float& w,
                            float& h) const {
                std::vector<float> colWidth, rowHeight;
                GridMetrics(n, live, availW, availH, colWidth, rowHeight);
                w = h = 0;
                for (float v : colWidth)
                    w += v;
                for (float v : rowHeight)
                    h += v;
            }

            void PlaceGrid(LNode& n, std::vector<LNode*>& live, float ax, float ay) {
                std::vector<float> colWidth, rowHeight;
                GridMetrics(n, live, n.w, n.h, colWidth, rowHeight);
                // Prefix sums make large grids linear in the number of controls.
                std::vector<float> x(colWidth.size() + 1, 0), y(rowHeight.size() + 1, 0);
                for (size_t c = 0; c < colWidth.size(); ++c)
                    x[c + 1] = x[c] + colWidth[c];
                for (size_t r = 0; r < rowHeight.size(); ++r)
                    y[r + 1] = y[r] + rowHeight[r];
                for (size_t i = 0; i < live.size(); ++i) {
                    size_t c, r;
                    if (!GridCell(n, *live[i], i, static_cast<int>(colWidth.size()),
                                  static_cast<int>(rowHeight.size()), c, r)) {
                        live[i]->visible = false;
                        continue;
                    }
                    float ox = 0, oy = 0;
                    Offset(*live[i], n.w, n.h, ox, oy);
                    float cx = 0, cy = 0;
                    if (n.Bool("use_child_anchors", false))
                        AnchorPosition(*live[i], colWidth[c], rowHeight[r], cx, cy);
                    live[i]->x = x[c] + cx + ox;
                    live[i]->y = y[r] + cy + oy;
                    Place(*live[i], ax + live[i]->x, ay + live[i]->y);
                }
            }

            static void AnchorFraction(const std::string& name, float& fx, float& fy) {
                fx = fy = 0.5f;
                if (name.empty() || name == "center")
                    return;
                if (name == "top_left") {
                    fx = 0;
                    fy = 0;
                } else if (name == "top_middle") {
                    fx = 0.5f;
                    fy = 0;
                } else if (name == "top_right") {
                    fx = 1;
                    fy = 0;
                } else if (name == "left_middle") {
                    fx = 0;
                    fy = 0.5f;
                } else if (name == "right_middle") {
                    fx = 1;
                    fy = 0.5f;
                } else if (name == "bottom_left") {
                    fx = 0;
                    fy = 1;
                } else if (name == "bottom_middle") {
                    fx = 0.5f;
                    fy = 1;
                } else if (name == "bottom_right") {
                    fx = 1;
                    fy = 1;
                }
            }

            void AnchorPosition(const LNode& k, float pw, float ph, float& x, float& y) const {
                float ffx, ffy, tfx, tfy;
                AnchorFraction(k.Str("anchor_from"), ffx, ffy);
                AnchorFraction(k.Str("anchor_to"), tfx, tfy);
                x = pw * ffx - k.w * tfx;
                y = ph * ffy - k.h * tfy;
            }

            void Offset(const LNode& k, float pw, float ph, float& x, float& y) const {
                x = y = 0;
                const json::Value* o = k.Get("offset");
                if (o && o->IsArray() && o->array.size() >= 2) {
                    for (int axis = 0; axis < 2; axis++) {
                        const Dim d = ParseDim(o->array[static_cast<size_t>(axis)]);
                        DimContext c;
                        c.parent = axis == 0 ? pw : ph;
                        c.parentX = k.w;
                        c.parentY = k.h;
                        float v = 0;
                        if (EvalDim(d, c, v))
                            (axis == 0 ? x : y) = v;
                    }
                }
                if (k.Bool("use_anchored_offset", false)) {
                    if (const json::Value* v = k.bag.Find("#anchored_offset_value_x"); v && v->IsNumber())
                        x += static_cast<float>(v->number);
                    if (const json::Value* v = k.bag.Find("#anchored_offset_value_y"); v && v->IsNumber())
                        y += static_cast<float>(v->number);
                }
                if (const json::Value* v = k.bag.Find("#offset"); v && v->IsArray() && v->array.size() >= 2) {
                    x += static_cast<float>(v->array[0].NumberOr(0));
                    y += static_cast<float>(v->array[1].NumberOr(0));
                }
            }
        };
    }
    std::unique_ptr<LNode> EvaluateTree(const Node& root, const UiData& data, const UiServices& services,
                                        float guiW, float guiH) {
        Evaluator evaluator(data, services);
        if (AnimHost* host = services.anim) {
            host->epoch++;
            host->animating = false;
            const std::string key = root.ns + "." + (root.path.empty() ? root.name : root.path);
            if (host->rootKey != key) {
                const bool switching = !host->rootKey.empty();
                host->rootKey = key;
                if (switching) {
                    host->recs.clear();
                    host->bindingRecs.clear();
                    host->events.clear();
                    host->eventSerials.clear();
                }
                host->Fire("screen.entrance_push");
            }
            host->destroyed.clear();
            host->destroyedSeen.clear();
            for (const auto& rec : host->recs)
                if (rec.second.finished && !rec.second.destroyName.empty())
                    host->destroyed.insert(rec.second.destroyName);
        }
        auto tree = evaluator.Instantiate(root, {}, nullptr, 0, 1.0f);
        if (AnimHost* host = services.anim)
            for (auto it = host->recs.begin(); it != host->recs.end();)
                it = (it->second.seen != host->epoch &&
                      (it->second.destroyName.empty() ||
                       !host->destroyedSeen.contains(it->second.destroyName)))
                         ? host->recs.erase(it)
                         : std::next(it);
        if (AnimHost* host = services.anim)
            std::erase_if(host->bindingRecs,
                          [&](const auto& entry) { return host->epoch - entry.second.seen > 600; });
        if (!tree)
            return nullptr;
        if (AnimHost* host = services.anim; host && host->events.contains("screen.exit_pop")) {
            std::unordered_set<std::string> visible;
            const auto visit = [&](const auto& self, const LNode& node) -> void {
                if (!node.visible)
                    return;
                visible.insert(node.instanceKey);
                for (const auto& child : node.kids)
                    self(self, *child);
            };
            visit(visit, *tree);
            for (auto& [key, rec] : host->recs)
                if (rec.transitionEvent == "screen.exit_pop" && !visible.contains(rec.ownerKey))
                    rec.transitionUntil = host->now;
        }
        evaluator.Measure(*tree, guiW, guiH, kUnknown, kUnknown, kUnknown, kUnknown, true);
        tree->w = guiW;
        tree->h = guiH;
        evaluator.Place(*tree, 0, 0);
        evaluator.FitScrollbars(*tree);
        return tree;
    }
}

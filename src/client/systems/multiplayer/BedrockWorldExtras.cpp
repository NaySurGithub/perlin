#include "client/systems/camera/BuiltinCameraPresets.hpp"
#include "client/systems/multiplayer/BedrockSession.hpp"
#include "client/systems/multiplayer/CameraEasing.hpp"
#include "client/systems/multiplayer/NbtJson.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"
#include "util/SimClock.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>

namespace perlin {
    using namespace proto;

    namespace {
        constexpr std::array kPrimitiveShapeDataTypes{
            PrimitiveShapeShapeDataType::Line, PrimitiveShapeShapeDataType::Box,
            PrimitiveShapeShapeDataType::Sphere, PrimitiveShapeShapeDataType::Sphere,
            PrimitiveShapeShapeDataType::Text, PrimitiveShapeShapeDataType::Arrow,
            PrimitiveShapeShapeDataType::Cylinder, PrimitiveShapeShapeDataType::Pyramid,
            PrimitiveShapeShapeDataType::Ellipsoid, PrimitiveShapeShapeDataType::Cone};

        double PrimitiveShapeTime() {
            return std::chrono::duration<double>(SimClock::Now().time_since_epoch()).count();
        }

        void PatchPrimitiveShape(PrimitiveShape& shape, const PrimitiveShape& update) {
            auto patch = [](auto& value, const auto& next) {
                if (next)
                    value = next;
            };
            patch(shape.location, update.location);
            patch(shape.scale, update.scale);
            patch(shape.rotation, update.rotation);
            patch(shape.totalTimeLeft, update.totalTimeLeft);
            patch(shape.maxRenderDistance, update.maxRenderDistance);
            patch(shape.color, update.color);
            patch(shape.dimensionId, update.dimensionId);
            patch(shape.attachedToEntityId, update.attachedToEntityId);
            if (update.shapeDataType != kPrimitiveShapeDataTypes[static_cast<size_t>(*shape.type)])
                return;
            if (const auto* arrow = std::get_if<ShapeArrow>(&update.extraShapeData)) {
                ShapeArrow retained;
                if (auto* previous = std::get_if<ShapeArrow>(&shape.extraShapeData))
                    retained = *previous;
                patch(retained.endLocation, arrow->endLocation);
                patch(retained.arrowHeadLength, arrow->arrowHeadLength);
                patch(retained.arrowHeadRadius, arrow->arrowHeadRadius);
                patch(retained.segmentCount, arrow->segmentCount);
                shape.extraShapeData = retained;
            } else {
                shape.extraShapeData = update.extraShapeData;
            }
            shape.shapeDataType = update.shapeDataType;
        }

        void PutVarint(std::vector<uint8_t>& o, uint32_t v) {
            while (v >= 0x80) {
                o.push_back(static_cast<uint8_t>(v | 0x80));
                v >>= 7;
            }
            o.push_back(static_cast<uint8_t>(v));
        }

        void PutName(std::vector<uint8_t>& o, uint8_t type, const std::string& name) {
            o.push_back(type);
            PutVarint(o, static_cast<uint32_t>(name.size()));
            o.insert(o.end(), name.begin(), name.end());
        }

        void PutString(std::vector<uint8_t>& o, const std::string& k, const std::string& v) {
            PutName(o, 8, k);
            PutVarint(o, static_cast<uint32_t>(v.size()));
            o.insert(o.end(), v.begin(), v.end());
        }

        void PutInt(std::vector<uint8_t>& o, const std::string& k, int32_t v) {
            PutName(o, 3, k);
            PutVarint(o, (static_cast<uint32_t>(v) << 1) ^ static_cast<uint32_t>(v >> 31));
        }

        void PutByte(std::vector<uint8_t>& o, const std::string& k, uint8_t v) {
            PutName(o, 1, k);
            o.push_back(v);
        }

        std::vector<uint8_t> SignNbt(int x, int y, int z, bool front, const std::string& text,
                                     const BlockEntity* old) {
            std::vector<uint8_t> o;
            PutName(o, 10, "");
            PutString(o, "id", "Sign");
            PutInt(o, "x", x);
            PutInt(o, "y", y);
            PutInt(o, "z", z);
            PutByte(o, "isMovable", 1);
            PutByte(o, "IsWaxed", 0);
            auto face = [&](const char* key, const std::string& t, uint32_t color, bool glow) {
                PutName(o, 10, key);
                PutString(o, "Text", t);
                PutInt(o, "SignTextColor", static_cast<int32_t>(color));
                PutByte(o, "IgnoreLighting", glow ? 1 : 0);
                PutByte(o, "HideGlowOutline", 0);
                PutString(o, "TextOwner", "");
                PutByte(o, "PersistFormatting", 1);
                o.push_back(0);
            };
            const SignFace empty;
            const SignFace& f = old ? old->front : empty;
            const SignFace& b = old ? old->back : empty;
            if (front) {
                face("FrontText", text, f.color, f.glow);
                face("BackText", b.text, b.color, b.glow);
            } else {
                face("FrontText", f.text, f.color, f.glow);
                face("BackText", text, b.color, b.glow);
            }
            o.push_back(0);
            return o;
        }
    }

    bool BedrockSession::TakeSignRequest(SignEditRequest& out) {
        std::lock_guard<std::mutex> lk(worldExtraMutex);
        if (signRequests.empty())
            return false;
        out = signRequests.front();
        signRequests.pop_front();
        return true;
    }

    bool BedrockSession::SendSignText(int x, int y, int z, bool front, const std::string& text) {
        const BlockEntity* old = nullptr;
        BlockEntity copy;
        if (blockEntities.Get(x, y, z, copy)) {
            old = &copy;
        }
        BlockEntityDataPacket p;
        p.position = {x, y, z};
        p.nbt.bytes = SignNbt(x, y, z, front, text, old);
        return Send(p);
    }

    int BedrockSession::WindowProperty(int window, int property, int fallback) const {
        std::lock_guard lock(statusMutex);
        if (!inventoryOpen || window != inventoryWindow)
            return fallback;
        const auto value = windowData.find(property);
        return value == windowData.end() ? fallback : value->second;
    }

    void BedrockSession::ResetPrimitiveShapes() {
        std::lock_guard lock(worldExtraMutex);
        primitiveShapes.clear();
    }

    std::vector<PrimitiveShape> BedrockSession::VisiblePrimitiveShapes() {
        std::lock_guard lock(worldExtraMutex);
        const double now = PrimitiveShapeTime();
        std::erase_if(primitiveShapes, [now](const auto& entry) {
            return entry.expiresAt != 0 && now >= entry.expiresAt;
        });
        std::vector<PrimitiveShape> visible;
        const int dimension = DimensionId();
        for (const auto& entry : primitiveShapes) {
            const int shapeDimension = entry.shape.dimensionId.value_or(3);
            if (shapeDimension == 3 || shapeDimension == dimension)
                visible.push_back(entry.shape);
        }
        return visible;
    }

    bool BedrockSession::TakeNpcDialogue(NpcDialogueView& out) {
        std::lock_guard<std::mutex> lk(worldExtraMutex);
        if (npcDialogues.empty())
            return false;
        out = std::move(npcDialogues.front());
        npcDialogues.pop_front();
        return true;
    }

    bool BedrockSession::TakeTrade(TradeView& out) {
        std::lock_guard<std::mutex> lk(worldExtraMutex);
        if (!pendingTrade)
            return false;
        out = std::move(*pendingTrade);
        pendingTrade.reset();
        return true;
    }

    std::optional<BedrockSession::MapView> BedrockSession::Map(int64_t id) const {
        std::lock_guard<std::mutex> lk(worldExtraMutex);
        auto it = maps.find(id);
        if (it == maps.end())
            return std::nullopt;
        return it->second;
    }

    void BedrockSession::ParsePropertySchema(const std::vector<uint8_t>& bytes) {
        if (bytes.empty())
            return;
        json::Value root;
        if (!NetworkNbtToJson(bytes, root))
            return;
        const json::Value* type = root.Find("type");
        const json::Value* list = root.Find("properties");
        if (!type || !type->IsString() || !list || !list->IsArray())
            return;
        std::vector<PropertyDef> defs;
        for (const json::Value& entry : list->array) {
            PropertyDef d;
            if (const json::Value* n = entry.Find("name"))
                d.name = n->StringOr("");
            if (const json::Value* t = entry.Find("type"))
                d.type = static_cast<int>(t->NumberOr(0));
            if (const json::Value* v = entry.Find("enum"); v && v->IsArray())
                for (const json::Value& item : v->array)
                    d.values.push_back(item.StringOr(""));
            defs.push_back(std::move(d));
        }
        std::lock_guard<std::mutex> lk(propertyMutex);
        propertySchemas[type->string] = std::move(defs);
        for (const auto& [uid, overrides] : entityPropertyOverrides) {
            entity::Entity target;
            if (entities.FindUnique(uid, target) && target.type == type->string)
                RefreshEntityPropertyOverridesLocked(target.runtimeId, uid, target.type);
        }
    }

    void BedrockSession::ApplyEntityProperties(uint64_t rid, int64_t uid, const std::string& type,
                                               const EntityProperties& props) {
        std::lock_guard lock(propertyMutex);
        RefreshEntityPropertyOverridesLocked(rid, uid, type);
        const auto schema = propertySchemas.find(type);
        if (schema == propertySchemas.end())
            return;
        const std::vector<PropertyDef>& defs = schema->second;
        for (const EntityPropertiesIntsEntry& i : props.ints) {
            if (i.index >= defs.size() || defs[i.index].name.empty())
                continue;
            const PropertyDef& d = defs[i.index];
            entities.SetProperty(rid, d.name, static_cast<float>(i.value));
            if (d.type == 3 && i.value >= 0 && static_cast<size_t>(i.value) < d.values.size())
                entities.SetPropertyText(rid, d.name, d.values[static_cast<size_t>(i.value)]);
        }
        for (const EntityPropertiesFloatsEntry& f : props.floats)
            if (f.index < defs.size() && !defs[f.index].name.empty())
                entities.SetProperty(rid, defs[f.index].name, f.value);
    }

    void BedrockSession::ResetEntityPropertyOverrides() {
        std::lock_guard lock(propertyMutex);
        entityPropertyOverrides.clear();
        entities.ClearPropertyOverrides();
    }

    void BedrockSession::RefreshEntityPropertyOverridesLocked(uint64_t rid, int64_t uid, const std::string& type) {
        const auto schema = propertySchemas.find(type);
        const auto raw = entityPropertyOverrides.find(uid);
        entity::Entity::PropertyOverrides overrides;
        if (schema != propertySchemas.end() && raw != entityPropertyOverrides.end()) {
            const auto& defs = schema->second;
            for (const auto& [index, value] : raw->second) {
                if (index >= defs.size() || defs[index].name.empty())
                    continue;
                const PropertyDef& def = defs[index];
                if (const auto* i = std::get_if<int32_t>(&value)) {
                    auto& property = overrides[def.name];
                    property.value = static_cast<float>(*i);
                    if (def.type == 3 && *i >= 0 && static_cast<size_t>(*i) < def.values.size())
                        property.text = def.values[static_cast<size_t>(*i)];
                } else {
                    overrides.insert_or_assign(def.name,
                                               entity::Entity::PropertyOverride{std::get<float>(value), {}});
                }
            }
        }
        entities.SetPropertyOverrides(rid, std::move(overrides));
    }

    namespace {
        template <class Points, class Progress, class Rotation>
        CameraSpline SplineFrom(const std::string& name, float total, const std::string& type, const Points& curve,
                                const Progress& progress, const Rotation& rotation) {
            CameraSpline sp;
            sp.name = name;
            sp.type = type;
            sp.totalTime = total;
            for (const auto& c : curve)
                sp.curve.emplace_back(c.x, c.y, c.z);
            for (const auto& k : progress) {
                CameraSpline::Progress q;
                q.value = k.value;
                q.time = k.time;
                if (k.hasEaseType && k.easeType)
                    q.ease = CameraEaseIndex(*k.easeType);
                sp.progress.push_back(q);
            }
            for (const auto& k : rotation) {
                CameraSpline::Rotation q;
                q.value = {k.value.x, k.value.y, k.value.z};
                q.time = k.time;
                if (k.hasEaseType && k.easeType)
                    q.ease = CameraEaseIndex(*k.easeType);
                sp.rotation.push_back(q);
            }
            return sp;
        }

        void StartPacketSpline(CameraEffects& camera, CameraSpline spline) {
            for (char& c : spline.type)
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c - 'A' + 'a');
            if (spline.type != "catmullrom" && spline.type != "linear")
                return;
            camera.StartSpline(spline);
        }
    }

    void BedrockSession::RegisterWorldExtraHandlers() {
        On<SyncEntityPropertyPacket>(
            [this](const SyncEntityPropertyPacket& p) { ParsePropertySchema(p.nbt.bytes); });

        On<PlayerUpdateEntityOverridesPacket>([this](const PlayerUpdateEntityOverridesPacket& p) {
            if (state != State::InGame || !startGameSeen)
                return;

            std::lock_guard lock(propertyMutex);
            switch (p.type) {
            case PlayerUpdateEntityOverridesPacketType::ClearAll:
                entityPropertyOverrides.erase(p.entityUniqueId);
                break;
            case PlayerUpdateEntityOverridesPacketType::Remove:
                if (const auto target = entityPropertyOverrides.find(p.entityUniqueId);
                    target != entityPropertyOverrides.end()) {
                    target->second.erase(p.propertyIndex);
                    if (target->second.empty())
                        entityPropertyOverrides.erase(target);
                }
                break;
            case PlayerUpdateEntityOverridesPacketType::SetInt: {
                const auto* value = std::get_if<int32_t>(&p.value);
                if (!value)
                    return;
                entityPropertyOverrides[p.entityUniqueId].insert_or_assign(p.propertyIndex, *value);
                break;
            }
            case PlayerUpdateEntityOverridesPacketType::SetFloat: {
                const auto* value = std::get_if<float>(&p.value);
                if (!value || !std::isfinite(*value))
                    return;
                entityPropertyOverrides[p.entityUniqueId].insert_or_assign(p.propertyIndex, *value);
                break;
            }
            default:
                return;
            }
            entity::Entity target;
            if (entities.FindUnique(p.entityUniqueId, target))
                RefreshEntityPropertyOverridesLocked(target.runtimeId, target.uniqueId, target.type);
        });

        On<BlockEntityDataPacket>([this](const BlockEntityDataPacket& p) {
            json::Value json;
            if (!NetworkNbtToJson(p.nbt.bytes, json) || !json.IsObject())
                return;
            std::lock_guard commitLock(chunkCommitMutex);
            if (!ChunkInputCurrent())
                return;
            const int y = static_cast<int32_t>(p.position.y);
            blockEntities.Set(p.position.x, y, p.position.z, json);
            RecordChunkBlockEntityUpdate(p.position.x, y, p.position.z);
        });

        On<OpenSignPacket>([this](const OpenSignPacket& p) {
            if (GetRuntimeId() == 0 || !netLevel.HasChunk(p.position.x >> 4, p.position.z >> 4))
                return;
            BlockEntity existing;
            if (!blockEntities.Get(p.position.x, p.position.y, p.position.z, existing) ||
                (existing.id != "Sign" && existing.id != "HangingSign"))
                return;
            const std::string& text = p.isFront ? existing.front.text : existing.back.text;
            std::vector<std::string> lines(4);
            size_t from = 0;
            for (size_t i = 0; i < 4 && from <= text.size(); i++) {
                const size_t end = text.find('\n', from);
                lines[i] = text.substr(from, end == std::string::npos ? std::string::npos : end - from);
                if (end == std::string::npos)
                    break;
                from = end + 1;
            }
            json::Value form = json::Value::MakeObject();
            form.Set("type", json::Value("custom_form"));
            form.Set("title", json::Value(p.isFront ? "Edit Sign" : "Edit Sign (Back)"));
            json::Value content = json::Value::MakeArray();
            for (size_t i = 0; i < 4; i++) {
                json::Value input = json::Value::MakeObject();
                input.Set("type", json::Value("input"));
                input.Set("text", json::Value("Line " + std::to_string(i + 1)));
                input.Set("placeholder", json::Value(""));
                input.Set("default", json::Value(lines[i]));
                content.Push(std::move(input));
            }
            form.Set("content", std::move(content));
            const uint32_t id = 0xF0000000u + signFormSerial++;
            std::lock_guard<std::mutex> lk(serverUiMutex);
            signForms[id] = {p.position.x, p.position.y, p.position.z, p.isFront};
            pendingForms.push_back({.id = id, .signEditor = true, .json = form.Dump()});
            if (pendingForms.size() > 16)
                pendingForms.pop_front();
        });

        On<TickSyncPacket>([this](const TickSyncPacket& p) {
            TickSyncPacket reply;
            reply.requestTime = p.requestTime;
            reply.responseTime = static_cast<int64_t>(serverTick);
            Send(reply);
        });

        On<ContainerSetDataPacket>([this](const ContainerSetDataPacket& p) {
            if (runtimeId == 0)
                return;
            std::lock_guard lock(statusMutex);
            if (inventoryOpen && static_cast<int>(p.windowId) == inventoryWindow)
                windowData[p.property] = p.value;
        });

        On<ClientboundMapItemDataPacket>([this](const ClientboundMapItemDataPacket& p) {
            std::lock_guard<std::mutex> lk(worldExtraMutex);
            MapView& m = maps[p.mapId];
            m.locked = p.locked;
            if (p.width && p.height && p.pixels) {
                const int w = *p.width, h = *p.height;
                const int ox = p.xOffset ? *p.xOffset : 0, oy = p.yOffset ? *p.yOffset : 0;
                if (w > 0 && h > 0 && static_cast<size_t>(w) * h <= p.pixels->size()) {
                    if (m.pixels.empty())
                        m.pixels.assign(128 * 128, 0);
                    for (int y = 0; y < h; y++) {
                        for (int x = 0; x < w; x++) {
                            const int tx = ox + x, ty = oy + y;
                            if (tx < 0 || ty < 0 || tx >= m.width || ty >= m.height)
                                continue;
                            m.pixels[static_cast<size_t>(ty) * m.width + tx] =
                                static_cast<uint32_t>((*p.pixels)[static_cast<size_t>(y) * w + x]);
                        }
                    }
                    m.revision++;
                }
            }
        });

        On<PrimitiveShapesPacket>([this](const PrimitiveShapesPacket& p) {
            if (state != State::InGame || runtimeId == 0)
                return;
            std::lock_guard lock(worldExtraMutex);
            const double now = PrimitiveShapeTime();
            std::erase_if(primitiveShapes, [now](const auto& entry) {
                return entry.expiresAt != 0 && now >= entry.expiresAt;
            });
            for (const PrimitiveShape& update : p.shapes) {
                auto entry = std::ranges::find_if(primitiveShapes, [&](const auto& shape) {
                    return shape.shape.networkId == update.networkId;
                });
                if (!update.type) {
                    if (entry != primitiveShapes.end())
                        primitiveShapes.erase(entry);
                    continue;
                }
                if (entry == primitiveShapes.end()) {
                    if (static_cast<size_t>(*update.type) >= kPrimitiveShapeDataTypes.size())
                        continue;
                    entry = primitiveShapes.emplace(primitiveShapes.end());
                    entry->shape.networkId = update.networkId;
                    entry->shape.type = update.type;
                }
                PatchPrimitiveShape(entry->shape, update);
                if (update.totalTimeLeft && std::isfinite(*update.totalTimeLeft))
                    entry->expiresAt = *update.totalTimeLeft == 0 ? 0 : now + *update.totalTimeLeft;
            }
        });

        On<NpcDialoguePacket>([this](const NpcDialoguePacket& p) {
            std::lock_guard<std::mutex> lk(worldExtraMutex);
            NpcDialogueView v;
            v.entityId = p.entityId;
            v.dialogue = p.dialogue;
            v.screenName = p.screenName;
            v.npcName = p.npcName;
            v.actionJson = p.actionJson;
            v.open = static_cast<int>(p.actionType) == 0;
            npcDialogues.push_back(std::move(v));
        });

        On<UpdateTradePacket>([this](const UpdateTradePacket& p) {
            std::lock_guard<std::mutex> lk(worldExtraMutex);
            TradeView t;
            t.windowId = static_cast<int>(p.windowId);
            t.title = p.displayName;
            t.offers = p.offers.bytes;
            t.villagerUid = static_cast<int64_t>(p.villagerUniqueId);
            t.newUi = p.newTradingUi;
            pendingTrade = std::move(t);
        });

        On<CameraShakePacket>([this](const CameraShakePacket& p) {
            if (runtimeId == 0)
                return;
            if (p.action == CameraShakePacketAction::Stop)
                cameraEffects.StopShake();
            else if (p.action == CameraShakePacketAction::Add)
                cameraEffects.Shake(p.intensity, p.duration, p.type);
        });

        On<PlayerFogPacket>([this](const PlayerFogPacket& p) {
            if (runtimeId != 0)
                cameraEffects.SetFog(p.stack);
        });

        On<ClientboundControlsSchemePacket>([this](const ClientboundControlsSchemePacket& p) {
            if (runtimeId != 0)
                cameraEffects.SetControlScheme(static_cast<int>(p.scheme));
        });

        On<CameraPresetsPacket>([this](const CameraPresetsPacket& p) {
            std::vector<CameraPreset> list;
            for (const auto& c : p.presets) {
                CameraPreset r;
                r.name = c.name;
                r.parent = c.parent;
                r.positionComponents = {c.position.x, c.position.y, c.position.z};
                r.rotationComponents = {c.rotation.x, c.rotation.y};
                if (c.position.x && c.position.y && c.position.z)
                    r.position = glm::vec3(*c.position.x, *c.position.y, *c.position.z);
                if (c.rotation.x && c.rotation.y)
                    r.rotation = glm::vec2(*c.rotation.x, *c.rotation.y);
                if (c.offset)
                    r.offset = glm::vec2(c.offset->x, c.offset->z);
                if (c.entityOffset)
                    r.entityOffset = glm::vec3(c.entityOffset->x, c.entityOffset->y, c.entityOffset->z);
                if (c.rotationSpeed)
                    r.rotationSpeed = *c.rotationSpeed;
                if (c.snapToTarget)
                    r.snapToTarget = *c.snapToTarget;
                if (c.continueTargeting)
                    r.continueTargeting = *c.continueTargeting;
                if (c.trackingRadius)
                    r.trackingRadius = *c.trackingRadius;
                if (c.radius)
                    r.radius = *c.radius;
                r.yawLimitMin = c.yawLimitMin;
                r.yawLimitMax = c.yawLimitMax;
                r.playerEffects = c.playerEffects;
                if (c.aimAssist) {
                    auto& assist = r.aimAssist.emplace();
                    assist.presetId = c.aimAssist->presetId;
                    if (c.aimAssist->targetMode)
                        assist.targetMode = static_cast<int>(*c.aimAssist->targetMode);
                    if (c.aimAssist->angle)
                        assist.angle = glm::vec2(c.aimAssist->angle->x, c.aimAssist->angle->z);
                    assist.distance = c.aimAssist->distance;
                }
                if (c.startingRotation)
                    r.startingRotation = glm::vec2(c.startingRotation->x, c.startingRotation->z);
                r.applyStartingRotation = c.applyInheritedStartingRotation;
                if (c.controlScheme)
                    r.controlScheme = static_cast<int>(*c.controlScheme);
                if (c.audioListener)
                    r.audioListener = *c.audioListener;
                if (c.horizontalRotationLimit)
                    r.horizontalLimit = glm::vec2(c.horizontalRotationLimit->x, c.horizontalRotationLimit->z);
                if (c.verticalRotationLimit)
                    r.verticalLimit = glm::vec2(c.verticalRotationLimit->x, c.verticalRotationLimit->z);
                list.push_back(std::move(r));
            }
            // Built-in cameras exist even when the server has no custom
            // camera definitions (for example, the embedded Perlite server).
            // Keep the packet's authoritative order whenever it is populated.
            if (list.empty()) {
                for (const auto name : camera::kBuiltinPresets) {
                    CameraPreset preset;
                    preset.name = std::string(name);
                    list.push_back(std::move(preset));
                }
            }
            if (PERLIN_ENV("PERLIN_TRACE_CAMERA"))
                Log("camera", "received {} camera presets ({} built-in fallback entries)",
                    p.presets.size(), p.presets.empty() ? list.size() : 0);
            cameraEffects.SetPresets(std::move(list));
        });

        On<CameraSplinePacket>([this](const CameraSplinePacket& p) {
            if (GetRuntimeId() == 0)
                return;
            std::vector<CameraSpline> list;
            list.reserve(p.splines.size());
            for (const auto& d : p.splines)
                list.push_back(SplineFrom(d.name, d.totalTime, d.splineType.value_or("catmullrom"),
                                          d.controlPoints, d.progressKeyFrames, d.rotationKeyFrames));
            cameraEffects.SetSplines(std::move(list));
        });

        On<CameraInstructionPacket>([this](const CameraInstructionPacket& p) {
            if (PERLIN_ENV("PERLIN_TRACE_CAMERA"))
                Log("camera", "instruction: set={} clear={} fade={} fov={} target={} spline={}",
                    static_cast<bool>(p.instructionSet), p.clear.value_or(false),
                    static_cast<bool>(p.fade), static_cast<bool>(p.fov),
                    static_cast<bool>(p.target), static_cast<bool>(p.spline));
            if (p.clear && *p.clear)
                cameraEffects.Clear();
            if (p.fade) {

                float in = 1.0f, wait = 0.5f, out = 1.0f;
                if (p.fade->timeData) {
                    in = p.fade->timeData->fadeInDuration;
                    wait = p.fade->timeData->waitDuration;
                    out = p.fade->timeData->fadeOutDuration;
                }
                const Vec3F c = p.fade->colorRgb ? *p.fade->colorRgb : Vec3F{};
                cameraEffects.Fade(in, wait, out, {c.x, c.y, c.z});
            }
            if (p.fov)
                cameraEffects.SetFov(p.fov->fieldOfView, p.fov->easeTime,
                                     CameraEaseIndex(p.fov->easeType, net::context::Protocol()), p.fov->clear);
            if (p.target) {
                std::optional<glm::vec3> off;
                if (p.target->offset)
                    off = glm::vec3(p.target->offset->x, p.target->offset->y, p.target->offset->z);
                cameraEffects.Target(p.target->entityUniqueId, off);
            }
            if (p.removeTarget && *p.removeTarget)
                cameraEffects.RemoveTarget();
            if (p.attachToEntity)
                cameraEffects.Attach(*p.attachToEntity);
            if (p.detachFromEntity && *p.detachFromEntity)
                cameraEffects.Detach();
            if (p.instructionSet) {
                const auto& s = *p.instructionSet;
                CameraSet set;
                set.presetIndex = s.runtimeId;
                if (s.position)
                    set.position = glm::vec3(s.position->x, s.position->y, s.position->z);
                if (s.rotation)
                    set.rotation = glm::vec2(s.rotation->x, s.rotation->z);
                if (s.facing)
                    set.facing = glm::vec3(s.facing->x, s.facing->y, s.facing->z);
                if (s.offset)
                    set.offset = glm::vec2(s.offset->x, s.offset->z);
                if (s.entityOffset)
                    set.entityOffset = glm::vec3(s.entityOffset->x, s.entityOffset->y, s.entityOffset->z);
                set.useDefault = s.default_ && *s.default_;
                set.removeIgnoreStartingValues = s.removeIgnoreStartingValues;
                if (s.easeData) {
                    set.hasEase = true;
                    set.easeType = static_cast<int>(s.easeData->type);
                    set.easeDuration = s.easeData->duration;
                }
                if (PERLIN_ENV("PERLIN_TRACE_CAMERA") && !cameraEffects.PresetAt(set.presetIndex))
                    Log("camera", "ignored set instruction: unregistered runtime preset index {}",
                        set.presetIndex);
                cameraEffects.Set(set);
            }
            if (p.spline) {
                const auto& d = *p.spline;
                if (d.loadFromJson.value_or(false)) {
                    // Named playback uses the complete registered definition, including its
                    // duration. A missing definition leaves the active camera unchanged.
                    if (auto registered = cameraEffects.FindSpline(d.splineIdentifier.value_or(std::string())))
                        StartPacketSpline(cameraEffects, std::move(*registered));
                } else {
                    StartPacketSpline(cameraEffects,
                        SplineFrom(d.splineIdentifier.value_or(std::string()), d.totalTime,
                                   d.splineType.value_or("catmullrom"), d.curve, d.progressKeyFrames,
                                   d.rotationOptions));
                }
            }
        });
    }

    namespace {
        constexpr const char* kLegacySounds[] = {"ItemUseOn",
                                                 "Hit",
                                                 "Step",
                                                 "Fly",
                                                 "Jump",
                                                 "Break",
                                                 "Place",
                                                 "HeavyStep",
                                                 "Gallop",
                                                 "Fall",
                                                 "Ambient",
                                                 "AmbientBaby",
                                                 "AmbientInWater",
                                                 "Breathe",
                                                 "Death",
                                                 "DeathInWater",
                                                 "DeathToZombie",
                                                 "Hurt",
                                                 "HurtInWater",
                                                 "Mad",
                                                 "Boost",
                                                 "Bow",
                                                 "SquishBig",
                                                 "SquishSmall",
                                                 "FallBig",
                                                 "FallSmall",
                                                 "Splash",
                                                 "Fizz",
                                                 "Flap",
                                                 "Swim",
                                                 "Drink",
                                                 "Eat",
                                                 "Takeoff",
                                                 "Shake",
                                                 "Plop",
                                                 "Land",
                                                 "Saddle",
                                                 "Armor",
                                                 "ArmorStandPlace",
                                                 "AddChest",
                                                 "Throw",
                                                 "Attack",
                                                 "AttackNoDamage",
                                                 "AttackStrong",
                                                 "Warn",
                                                 "Shear",
                                                 "Milk",
                                                 "Thunder",
                                                 "Explode",
                                                 "Fire",
                                                 "Ignite",
                                                 "Fuse",
                                                 "Stare",
                                                 "Spawn",
                                                 "Shoot",
                                                 "BreakBlock",
                                                 "Launch",
                                                 "Blast",
                                                 "LargeBlast",
                                                 "Twinkle",
                                                 "Remedy",
                                                 "Unfect",
                                                 "LevelUp",
                                                 "BowHit",
                                                 "BulletHit",
                                                 "ExtinguishFire",
                                                 "ItemFizz",
                                                 "ChestOpen",
                                                 "ChestClosed",
                                                 "ShulkerBoxOpen",
                                                 "ShulkerBoxClosed",
                                                 "EnderChestOpen",
                                                 "EnderChestClosed",
                                                 "PowerOn",
                                                 "PowerOff",
                                                 "Attach",
                                                 "Detach",
                                                 "Deny",
                                                 "Tripod",
                                                 "Pop",
                                                 "DropSlot",
                                                 "Note",
                                                 "Thorns",
                                                 "PistonIn",
                                                 "PistonOut",
                                                 "Portal",
                                                 "Water",
                                                 "LavaPop",
                                                 "Lava",
                                                 "Burp",
                                                 "BucketFillWater",
                                                 "BucketFillLava",
                                                 "BucketEmptyWater",
                                                 "BucketEmptyLava",
                                                 "ArmorEquipChain",
                                                 "ArmorEquipDiamond",
                                                 "ArmorEquipGeneric",
                                                 "ArmorEquipGold",
                                                 "ArmorEquipIron",
                                                 "ArmorEquipLeather",
                                                 "ArmorEquipElytra",
                                                 "Record13",
                                                 "RecordCat",
                                                 "RecordBlocks",
                                                 "RecordChirp",
                                                 "RecordFar",
                                                 "RecordMall",
                                                 "RecordMellohi",
                                                 "RecordStal",
                                                 "RecordStrad",
                                                 "RecordWard",
                                                 "Record11",
                                                 "RecordWait",
                                                 "StopRecord",
                                                 "Flop",
                                                 "GuardianCurse",
                                                 "MobWarning",
                                                 "MobWarningBaby",
                                                 "Teleport",
                                                 "ShulkerOpen",
                                                 "ShulkerClose",
                                                 "Haggle",
                                                 "HaggleYes",
                                                 "HaggleNo",
                                                 "HaggleIdle",
                                                 "ChorusGrow",
                                                 "ChorusDeath",
                                                 "Glass",
                                                 "PotionBrewed",
                                                 "CastSpell",
                                                 "PrepareAttackSpell",
                                                 "PrepareSummon",
                                                 "PrepareWololo",
                                                 "Fang",
                                                 "Charge",
                                                 "CameraTakePicture",
                                                 "LeashKnotPlace",
                                                 "LeashKnotBreak",
                                                 "AmbientGrowl",
                                                 "AmbientWhine",
                                                 "AmbientPant",
                                                 "AmbientPurr",
                                                 "AmbientPurreow",
                                                 "DeathMinVolume",
                                                 "DeathMidVolume",
                                                 "ImitateBlaze",
                                                 "ImitateCaveSpider",
                                                 "ImitateCreeper",
                                                 "ImitateElderGuardian",
                                                 "ImitateEnderDragon",
                                                 "ImitateEnderman",
                                                 "ImitateEndermite",
                                                 "ImitateEvocationIllager",
                                                 "ImitateGhast",
                                                 "ImitateHusk",
                                                 "ImitateIllusionIllager",
                                                 "ImitateMagmaCube",
                                                 "ImitatePolarBear",
                                                 "ImitateShulker",
                                                 "ImitateSilverfish",
                                                 "ImitateSkeleton",
                                                 "ImitateSlime",
                                                 "ImitateSpider",
                                                 "ImitateStray",
                                                 "ImitateVex",
                                                 "ImitateVindicationIllager",
                                                 "ImitateWitch",
                                                 "ImitateWither",
                                                 "ImitateWitherSkeleton",
                                                 "ImitateWolf",
                                                 "ImitateZombie",
                                                 "ImitateZombiePigman",
                                                 "ImitateZombieVillager",
                                                 "EnderEyePlaced",
                                                 "EndPortalCreated",
                                                 "AnvilUse",
                                                 "BottleDragonBreath",
                                                 "PortalTravel",
                                                 "TridentHit",
                                                 "TridentReturn",
                                                 "TridentRiptide1",
                                                 "TridentRiptide2",
                                                 "TridentRiptide3",
                                                 "TridentThrow",
                                                 "TridentThunder",
                                                 "TridentHitGround",
                                                 "Default",
                                                 "FletchingTableUse",
                                                 "ElemConstructOpen",
                                                 "IceBombHit",
                                                 "BalloonPop",
                                                 "LtReactionIceBomb",
                                                 "LtReactionBleach",
                                                 "LtReactionElephantToothpaste",
                                                 "LtReactionElephantToothpaste2",
                                                 "LtReactionGlowStick",
                                                 "LtReactionGlowStick2",
                                                 "LtReactionLuminol",
                                                 "LtReactionSalt",
                                                 "LtReactionFertilizer",
                                                 "LtReactionFireball",
                                                 "LtReactionMagnesiumSalt",
                                                 "LtReactionMiscFire",
                                                 "LtReactionFire",
                                                 "LtReactionMiscExplosion",
                                                 "LtReactionMiscMystical",
                                                 "LtReactionMiscMystical2",
                                                 "LtReactionProduct",
                                                 "SparklerUse",
                                                 "GlowStickUse",
                                                 "SparklerActive",
                                                 "ConvertToDrowned",
                                                 "BucketFillFish",
                                                 "BucketEmptyFish",
                                                 "BubbleColumnUpwards",
                                                 "BubbleColumnDownwards",
                                                 "BubblePop",
                                                 "BubbleUpInside",
                                                 "BubbleDownInside",
                                                 "HurtBaby",
                                                 "DeathBaby",
                                                 "StepBaby",
                                                 "SpawnBaby",
                                                 "Born",
                                                 "TurtleEggBreak",
                                                 "TurtleEggCrack",
                                                 "TurtleEggHatched",
                                                 "LayEgg",
                                                 "TurtleEggAttacked",
                                                 "BeaconActivate",
                                                 "BeaconAmbient",
                                                 "BeaconDeactivate",
                                                 "BeaconPower",
                                                 "ConduitActivate",
                                                 "ConduitAmbient",
                                                 "ConduitAttack",
                                                 "ConduitDeactivate",
                                                 "ConduitShort",
                                                 "Swoop",
                                                 "BambooSaplingPlace",
                                                 "PreSneeze",
                                                 "Sneeze",
                                                 "AmbientTame",
                                                 "Scared",
                                                 "ScaffoldingClimb",
                                                 "CrossbowLoadingStart",
                                                 "CrossbowLoadingMiddle",
                                                 "CrossbowLoadingEnd",
                                                 "CrossbowShoot",
                                                 "CrossbowQuickChargeStart",
                                                 "CrossbowQuickChargeMiddle",
                                                 "CrossbowQuickChargeEnd",
                                                 "AmbientAggressive",
                                                 "AmbientWorried",
                                                 "CantBreed",
                                                 "ShieldBlock",
                                                 "LecternBookPlace",
                                                 "GrindstoneUse",
                                                 "Bell",
                                                 "CampfireCrackle",
                                                 "Roar",
                                                 "Stun",
                                                 "SweetBerryBushHurt",
                                                 "SweetBerryBushPick",
                                                 "CartographyTableUse",
                                                 "StonecutterUse",
                                                 "ComposterEmpty",
                                                 "ComposterFill",
                                                 "ComposterFillLayer",
                                                 "ComposterReady",
                                                 "BarrelOpen",
                                                 "BarrelClose",
                                                 "RaidHorn",
                                                 "LoomUse",
                                                 "AmbientInRaid",
                                                 "UicartographyTableUse",
                                                 "UistonecutterUse",
                                                 "UiloomUse",
                                                 "SmokerUse",
                                                 "BlastFurnaceUse",
                                                 "SmithingTableUse",
                                                 "Screech",
                                                 "Sleep",
                                                 "FurnaceUse",
                                                 "MooshroomConvert",
                                                 "MilkSuspiciously",
                                                 "Celebrate",
                                                 "JumpPrevent",
                                                 "AmbientPollinate",
                                                 "BeehiveDrip",
                                                 "BeehiveEnter",
                                                 "BeehiveExit",
                                                 "BeehiveWork",
                                                 "BeehiveShear",
                                                 "HoneybottleDrink",
                                                 "AmbientCave",
                                                 "Retreat",
                                                 "ConvertToZombified",
                                                 "Admire",
                                                 "StepLava",
                                                 "Tempt",
                                                 "Panic",
                                                 "Angry",
                                                 "AmbientMoodWarpedForest",
                                                 "AmbientMoodSoulsandValley",
                                                 "AmbientMoodNetherWastes",
                                                 "AmbientMoodBasaltDeltas",
                                                 "AmbientMoodCrimsonForest",
                                                 "RespawnAnchorCharge",
                                                 "RespawnAnchorDeplete",
                                                 "RespawnAnchorSetSpawn",
                                                 "RespawnAnchorAmbient",
                                                 "SoulEscapeQuiet",
                                                 "SoulEscapeLoud",
                                                 "RecordPigstep",
                                                 "LinkCompassToLodestone",
                                                 "UseSmithingTable",
                                                 "EquipNetherite",
                                                 "AmbientLoopWarpedForest",
                                                 "AmbientLoopSoulsandValley",
                                                 "AmbientLoopNetherWastes",
                                                 "AmbientLoopBasaltDeltas",
                                                 "AmbientLoopCrimsonForest",
                                                 "AmbientAdditionWarpedForest",
                                                 "AmbientAdditionSoulsandValley",
                                                 "AmbientAdditionNetherWastes",
                                                 "AmbientAdditionBasaltDeltas",
                                                 "AmbientAdditionCrimsonForest",
                                                 "SculkSensorPowerOn",
                                                 "SculkSensorPowerOff",
                                                 "BucketFillPowderSnow",
                                                 "BucketEmptyPowderSnow",
                                                 "PointedDripstoneCauldronDripWater",
                                                 "PointedDripstoneCauldronDripLava",
                                                 "PointedDripstoneDripWater",
                                                 "PointedDripstoneDripLava",
                                                 "CaveVinesPickBerries",
                                                 "BigDripleafTiltDown",
                                                 "BigDripleafTiltUp",
                                                 "CopperWaxOn",
                                                 "CopperWaxOff",
                                                 "Scrape",
                                                 "PlayerHurtDrown",
                                                 "PlayerHurtOnFire",
                                                 "PlayerHurtFreeze",
                                                 "UseSpyglass",
                                                 "StopUsingSpyglass",
                                                 "AmethystBlockChime",
                                                 "AmbientScreamer",
                                                 "HurtScreamer",
                                                 "DeathScreamer",
                                                 "MilkScreamer",
                                                 "JumpToBlock",
                                                 "PreRam",
                                                 "PreRamScreamer",
                                                 "RamImpact",
                                                 "RamImpactScreamer",
                                                 "SquidInkSquirt",
                                                 "GlowSquidInkSquirt",
                                                 "ConvertToStray",
                                                 "CakeAddCandle",
                                                 "ExtinguishCandle",
                                                 "AmbientCandle",
                                                 "BlockClick",
                                                 "BlockClickFail",
                                                 "SculkCatalystBloom",
                                                 "SculkShriekerShriek",
                                                 "WardenNearbyClose",
                                                 "WardenNearbyCloser",
                                                 "WardenNearbyClosest",
                                                 "WardenSlightlyAngry",
                                                 "RecordOtherside",
                                                 "Tongue",
                                                 "CrackIronGolem",
                                                 "RepairIronGolem",
                                                 "Listening",
                                                 "Heartbeat",
                                                 "HornBreak",
                                                 "_",
                                                 "SculkSpread",
                                                 "SculkCharge",
                                                 "SculkSensorPlace",
                                                 "SculkShriekerPlace",
                                                 "GoatCall0",
                                                 "GoatCall1",
                                                 "GoatCall2",
                                                 "GoatCall3",
                                                 "GoatCall4",
                                                 "GoatCall5",
                                                 "GoatCall6",
                                                 "GoatCall7",
                                                 "GoatCall8",
                                                 "GoatCall9",
                                                 "GoatHarmony0",
                                                 "GoatHarmony1",
                                                 "GoatHarmony2",
                                                 "GoatHarmony3",
                                                 "GoatHarmony4",
                                                 "GoatHarmony5",
                                                 "GoatHarmony6",
                                                 "GoatHarmony7",
                                                 "GoatHarmony8",
                                                 "GoatHarmony9",
                                                 "GoatMelody0",
                                                 "GoatMelody1",
                                                 "GoatMelody2",
                                                 "GoatMelody3",
                                                 "GoatMelody4",
                                                 "GoatMelody5",
                                                 "GoatMelody6",
                                                 "GoatMelody7",
                                                 "GoatMelody8",
                                                 "GoatMelody9",
                                                 "GoatBass0",
                                                 "GoatBass1",
                                                 "GoatBass2",
                                                 "GoatBass3",
                                                 "GoatBass4",
                                                 "GoatBass5",
                                                 "GoatBass6",
                                                 "GoatBass7",
                                                 "GoatBass8",
                                                 "GoatBass9",
                                                 "_",
                                                 "_",
                                                 "_",
                                                 "ImitateWarden",
                                                 "ListeningAngry",
                                                 "ItemGiven",
                                                 "ItemTaken",
                                                 "Disappeared",
                                                 "Reappeared",
                                                 "DrinkMilk",
                                                 "FrogspawnHatched",
                                                 "LaySpawn",
                                                 "FrogspawnBreak",
                                                 "SonicBoom",
                                                 "SonicCharge",
                                                 "SoundeventItemThrown",
                                                 "Record5",
                                                 "ConvertToFrog",
                                                 "RecordPlaying",
                                                 "EnchantingTableUse",
                                                 "StepSand",
                                                 "DashReady",
                                                 "BundleDropContents",
                                                 "BundleInsert",
                                                 "BundleRemoveOne",
                                                 "PressurePlateClickOff",
                                                 "PressurePlateClickOn",
                                                 "ButtonClickOff",
                                                 "ButtonClickOn",
                                                 "DoorOpen",
                                                 "DoorClose",
                                                 "TrapdoorOpen",
                                                 "TrapdoorClose",
                                                 "FenceGateOpen",
                                                 "FenceGateClose",
                                                 "Insert",
                                                 "Pickup",
                                                 "InsertEnchanted",
                                                 "PickupEnchanted",
                                                 "Brush",
                                                 "BrushCompleted",
                                                 "ShatterDecoratedPot",
                                                 "BreakDecoratedPot",
                                                 "SnifferEggCrack",
                                                 "SnifferEggHatched",
                                                 "WaxedSignInteractFail",
                                                 "RecordRelic",
                                                 "Bump",
                                                 "PumpkinCarve",
                                                 "ConvertHuskToZombie",
                                                 "PigDeath",
                                                 "HoglinZombified",
                                                 "AmbientUnderwaterEnter",
                                                 "AmbientUnderwaterExit",
                                                 "BottleFill",
                                                 "BottleEmpty",
                                                 "CrafterCraft",
                                                 "CrafterFail",
                                                 "DecoratedPotInsert",
                                                 "DecoratedPotInsertFail",
                                                 "CrafterDisableSlot",
                                                 "TrialSpawnerOpenShutter",
                                                 "TrialSpawnerEjectItem",
                                                 "TrialSpawnerDetectPlayer",
                                                 "TrialSpawnerSpawnMob",
                                                 "TrialSpawnerCloseShutter",
                                                 "TrialSpawnerAmbient",
                                                 "CopperBulbTurnOn",
                                                 "CopperBulbTurnOff",
                                                 "AmbientInAir",
                                                 "BreezeWindChargeBurst",
                                                 "ImitateBreeze",
                                                 "ArmadilloBrush",
                                                 "ArmadilloScuteDrop",
                                                 "EquipWolf",
                                                 "UnequipWolf",
                                                 "Reflect",
                                                 "VaultOpenShutter",
                                                 "VaultCloseShutter",
                                                 "VaultEjectItem",
                                                 "VaultInsertItem",
                                                 "VaultInsertItemFail",
                                                 "VaultAmbient",
                                                 "VaultActivate",
                                                 "VaultDeactive",
                                                 "HurtReduced",
                                                 "WindChargeBurst",
                                                 "ImitateBogged",
                                                 "WolfArmourCrack",
                                                 "WolfArmourBreak",
                                                 "WolfArmourRepair",
                                                 "MaceSmashAir",
                                                 "MaceSmashGround",
                                                 "TrialSpawnerChargeActivate",
                                                 "TrialSpawnerAmbientOminous",
                                                 "OminiousItemSpawnerSpawnItem",
                                                 "OminousBottleEndUse",
                                                 "MaceHeavySmashGround",
                                                 "OminousItemSpawnerSpawnItemBegin",
                                                 "_",
                                                 "ApplyEffectBadOmen",
                                                 "ApplyEffectRaidOmen",
                                                 "ApplyEffectTrialOmen",
                                                 "OminousItemSpawnerAboutToSpawnItem",
                                                 "RecordCreator",
                                                 "RecordCreatorMusicBox",
                                                 "RecordPrecipice",
                                                 "VaultRejectRewardedPlayer",
                                                 "ImitateDrowned",
                                                 "ImitateCreaking",
                                                 "BundleInsertFailed",
                                                 "SpongeAbsorb",
                                                 "_",
                                                 "BlockCreakingHeartTrail",
                                                 "CreakingHeartSpawn",
                                                 "Activate",
                                                 "Deactivate",
                                                 "Freeze",
                                                 "Unfreeze",
                                                 "Open",
                                                 "OpenLong",
                                                 "Close",
                                                 "CloseLong",
                                                 "ImitatePhantom",
                                                 "ImitateZoglin",
                                                 "ImitateGuardian",
                                                 "ImitateRavager",
                                                 "ImitatePillager",
                                                 "PlaceInWater",
                                                 "StateChange",
                                                 "ImitateHappyGhast",
                                                 "UniqueGeneric",
                                                 "RecordTears",
                                                 "TheEndLightFlash",
                                                 "LeadLeash",
                                                 "LeadUnleash",
                                                 "LeadBreak",
                                                 "Unsaddle",
                                                 "EquipCopper",
                                                 "RecordLavaChicken",
                                                 "PlaceItem",
                                                 "SingleItemSwap",
                                                 "MultiItemSwap",
                                                 "ItemEnchantLunge1",
                                                 "ItemEnchantLunge2",
                                                 "ItemEnchantLunge3",
                                                 "AttackCritical",
                                                 "ItemSpearAttackHit",
                                                 "ItemSpearAttackMiss",
                                                 "ItemWoodenSpearAttackHit",
                                                 "ItemWoodenSpearAttackMiss",
                                                 "ImitateParched",
                                                 "ImitateCamelHusk",
                                                 "ItemSpearUse",
                                                 "ItemWoodenSpearUse",
                                                 "SaddleInWater",
                                                 "ItemStoneSpearAttackHit",
                                                 "ItemIronSpearAttackHit",
                                                 "ItemCopperSpearAttackHit",
                                                 "ItemGoldenSpearAttackHit",
                                                 "ItemDiamondSpearAttackHit",
                                                 "ItemNetheriteSpearAttackHit",
                                                 "ItemStoneSpearAttackMiss",
                                                 "ItemIronSpearAttackMiss",
                                                 "ItemCopperSpearAttackMiss",
                                                 "ItemGoldenSpearAttackMiss",
                                                 "ItemDiamondSpearAttackMiss",
                                                 "ItemNetheriteSpearAttackMiss",
                                                 "ItemStoneSpearUse",
                                                 "ItemIronSpearUse",
                                                 "ItemCopperSpearUse",
                                                 "ItemGoldenSpearUse",
                                                 "ItemDiamondSpearUse",
                                                 "ItemNetheriteSpearUse",
                                                 "PauseGrowth",
                                                 "ResetGrowth",
                                                 "PushedByPlayer",
                                                 "Bounce",
                                                 "SlimeLanding",
                                                 "AbsorbBlock",
                                                 "EjectBlock",
                                                 "GeyserEruptionStart",
                                                 "GeyserEruptionActive",
                                                 "RecordBounce",
                                                 "BucketFillLandAnimal",
                                                 "BucketEmptyLandAnimal",
                                                 "GeyserContinuousEruptionStart",
                                                 "GeyserContinuousEruptionActive",
                                                 "Mount",
                                                 "Dismount",
                                                 "StrawBedBreakLeave",
                                                 "Undefined"};

        std::string LegacySoundName(uint32_t id) {
            return id < sizeof(kLegacySounds) / sizeof(kLegacySounds[0]) ? kLegacySounds[id] : std::string();
        }
    }

    void BedrockSession::RegisterProtocolExtras() {
        On<ClientboundUpdateSoundDataPacket>([this](const ClientboundUpdateSoundDataPacket& p) {
            SoundRequest request;
            request.kind = SoundRequest::Kind::Control;
            request.handle = p.serverSoundHandle;
            switch (p.update.type) {
            case SoundDataUpdateType::Stop:
                request.control = SoundRequest::Control::Stop;
                break;
            case SoundDataUpdateType::SetVolume:
                request.control = SoundRequest::Control::Volume;
                request.controlValue = p.update.volume;
                break;
            case SoundDataUpdateType::SetPitch:
                request.control = SoundRequest::Control::Pitch;
                request.controlValue = p.update.pitch;
                break;
            case SoundDataUpdateType::Fade:
                request.control = SoundRequest::Control::Fade;
                request.controlValue = p.update.targetVolume;
                request.controlDuration = p.update.duration;
                break;
            case SoundDataUpdateType::SeekTo:
                request.control = SoundRequest::Control::Seek;
                request.controlValue = p.update.seconds;
                break;
            case SoundDataUpdateType::Pause:
                request.control = SoundRequest::Control::Pause;
                break;
            case SoundDataUpdateType::Resume:
                request.control = SoundRequest::Control::Resume;
                break;
            default:
                return;
            }
            PushSound(std::move(request));
        });

        On<LevelSoundEventOldPacket>([this](const LevelSoundEventOldPacket& p) {
            const std::string name = LegacySoundName(p.soundId);
            if (name.empty())
                return;
            SoundRequest r;
            r.kind = SoundRequest::Kind::Level;
            r.name = name;
            r.x = p.position.x;
            r.y = p.position.y;
            r.z = p.position.z;
            r.extra = p.blockId;
            r.baby = p.isBabyMob;
            r.global = p.isGlobal;
            PushSound(std::move(r));
        });

        On<LevelSoundEventV2Packet>([this](const LevelSoundEventV2Packet& p) {
            const std::string name = LegacySoundName(p.soundId);
            if (name.empty())
                return;
            SoundRequest r;
            r.kind = SoundRequest::Kind::Level;
            r.name = name;
            r.x = p.position.x;
            r.y = p.position.y;
            r.z = p.position.z;
            r.extra = p.blockId;
            r.entityType = p.entityType;
            r.baby = p.isBabyMob;
            r.global = p.isGlobal;
            PushSound(std::move(r));
        });

        On<UpdateSoftEnumPacket>([this](const UpdateSoftEnumPacket& p) {
            using Action = UpdateSoftEnumPacketActionType;
            if (runtimeId == 0 || (p.actionType != Action::Add && p.actionType != Action::Remove &&
                                   p.actionType != Action::Update))
                return;
            std::lock_guard lock(commandMutex);
            bool matched = false;
            for (ui::CommandInfo& command : commands)
                for (auto& overload : command.overloads)
                    for (ui::CommandParam& param : overload) {
                        if (!param.softEnum || *param.softEnum != p.enumType)
                            continue;
                        matched = true;
                        switch (p.actionType) {
                        case Action::Add:
                            for (const auto& value : p.options)
                                if (std::ranges::find(param.values, value) == param.values.end())
                                    param.values.push_back(value);
                            break;
                        case Action::Remove:
                            std::erase_if(param.values, [&](const auto& value) {
                                return std::ranges::find(p.options, value) != p.options.end();
                            });
                            break;
                        case Action::Update:
                            param.values = p.options;
                            break;
                        }
                    }
            if (matched)
                ++commandVersion;
        });

        On<BlockEventPacket>([this](const BlockEventPacket& p) {
            if (p.type == BlockEventPacketType::ChangeState)
                blockEntities.SetLidOpen(p.position.x, p.position.y, p.position.z, p.data > 0);
        });
        // The client acknowledges a recognized actor locally without applying motion.
        On<MotionPredictionHintsPacket>([](const MotionPredictionHintsPacket&) {});
    }

    void BedrockSession::RegisterIgnoredHandlers() {
        // Kept for the mod host (the Perlin mod channel); only "perlin:" messages, and a bounded
        // number, so a server flooding them costs nothing.
        On<ScriptMessagePacket>([this](const ScriptMessagePacket& p) {
            if (!p.messageId.starts_with("perlin:") || p.messageId.size() > 7 + 64 || p.data.size() > (1u << 20))
                return;
            std::lock_guard<std::mutex> lk(scriptMutex);
            if (scriptMessages.size() < 1024)
                scriptMessages.push_back({p.messageId, p.data});
        });
        auto accept = [this]<class... T>() { (On<T>([](const T&) {}), ...); };
        accept.template
        operator()<AnimateEntityPacket, EmotePacket, HurtArmorPacket,
                   LevelEventGenericPacket, ServerPostMovePacket, SetLastHurtByPacket,
                   SimulationTypePacket, SpawnExperienceOrbPacket, UpdateBlockPropertiesPacket,
                   UpdateEquipmentPacket, ClientboundTextureShiftPacket,
                   SetMovementAuthorityPacket,
                   GraphicsOverrideParameterPacket, ServerScriptDebugDrawerPacket,
                   ClientboundAttributeLayerSyncPacket, ClientboundPlayAudioContentPacket,
                   CameraAimAssistPacket, CameraAimAssistPresetsPacket, CameraAimAssistActorPriorityPacket>();
    }
}

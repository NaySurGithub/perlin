#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "network/java/JavaLegacyText.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iostream>

namespace perlin {
    using namespace proto;

    namespace {
        json::Value StoreValue(const DataStoreValue& v) {
            if (auto x = std::get_if<bool>(&v.data))
                return json::Value(*x);
            if (auto x = std::get_if<double>(&v.data))
                return json::Value(*x);
            if (auto x = std::get_if<std::string>(&v.data))
                return json::Value(*x);
            return {};
        }
    }

    bool GameSession::TakeDduiScreen(ui::DduiScreen& out) {
        std::lock_guard lock(serverUi.mutex);
        if (serverUi.pendingDdui.empty())
            return false;
        out = std::move(serverUi.pendingDdui.front());
        serverUi.pendingDdui.pop_front();
        return true;
    }

    bool GameSession::ReadDduiScreen(const ui::DduiScreen& screen, json::Value& out,
                                     uint64_t& revision) const {
        std::lock_guard lock(serverUi.mutex);
        const auto* value = serverUi.dduiState.Read(screen.StoreName(), ui::DduiState::kVariableProperty);
        if (!value || !value->IsObject() || !serverUi.openDdui.contains(screen.formId))
            return false;
        if (revision != serverUi.dduiState.Revision())
            out = *value;
        revision = serverUi.dduiState.Revision();
        return true;
    }

    bool GameSession::DduiScreenIsOpen(uint32_t id) const {
        std::lock_guard lock(serverUi.mutex);
        return serverUi.openDdui.contains(id);
    }

    bool GameSession::SendDduiUpdate(const ui::DduiScreen& screen, const std::string& path,
                                     const json::Value& value) {
        // Older protocols name the store, property and path separately; their
        // data store packets do not carry over to the variable form.
        if (ServerProtocol() > 0 && ServerProtocol() < kBedrockProtocol)
            return false;
        const std::string store = screen.StoreName();
        ServerboundDataStorePacket p;
        p.variableName = ui::DduiState::VariableName(store, path);
        if (value.IsBool()) {
            p.value.dataType = DataStoreValueDataType::Bool;
            p.value.data = value.boolean;
        } else if (value.IsNumber() && std::isfinite(value.number)) {
            p.value.dataType = DataStoreValueDataType::Double;
            p.value.data = value.number;
        } else if (value.IsString()) {
            p.value.dataType = DataStoreValueDataType::String;
            p.value.data = value.string;
        } else
            return false;
        {
            std::lock_guard lock(serverUi.mutex);
            if (!serverUi.openDdui.contains(screen.formId))
                return false;
            const auto next = serverUi.dduiState.NextVariable(store, path);
            if (!next)
                return false;
            const auto* root = serverUi.dduiState.Read(store, ui::DduiState::kVariableProperty);
            const auto* previous = root ? ui::DduiState::At(*root, path) : nullptr;
            if (!previous || previous->type != value.type)
                return false;
            p.updateCount = *next;
        }
        if (!Send(p))
            return false;
        // Do not hold the state lock during transport callbacks. A newer server
        // count received in the meantime wins over the optimistic write.
        std::lock_guard lock(serverUi.mutex);
        if (!serverUi.openDdui.contains(screen.formId))
            return false;
        serverUi.dduiState.SetVariable(p.variableName, p.updateCount, value);
        return true;
    }

    bool GameSession::CloseDduiScreen(uint32_t id, const std::string& reason) {
        {
            std::lock_guard lock(serverUi.mutex);
            if (!serverUi.openDdui.erase(id))
                return false;
            std::erase_if(serverUi.pendingDdui, [&](const auto& s) {
                return s.formId == id;
            });
        }
        ServerboundDataDrivenScreenClosedPacket p;
        p.formId = id;
        p.closeReason = reason;
        return Send(p);
    }

    bool GameSession::TakeServerForm(ServerForm& out) {
        std::lock_guard<std::mutex> lk(serverUi.mutex);
        if (serverUi.pendingForms.empty())
            return false;
        out = std::move(serverUi.pendingForms.front());
        serverUi.pendingForms.pop_front();
        return true;
    }

    bool GameSession::SendFormResponse(uint32_t id, const std::string* data, bool busy) {
        if (id >= 0xE0000000u && id < 0xF0000000u)
            return javaScreens.HandleLocalForm(id, data);
        if (id >= 0xF0000000u) {
            SignEditRequest request;
            bool known = false;
            {
                std::lock_guard<std::mutex> lk(serverUi.mutex);
                const auto it = serverUi.signForms.find(id);
                if (it != serverUi.signForms.end()) {
                    request = it->second;
                    serverUi.signForms.erase(it);
                    known = true;
                }
            }
            if (!known || !data)
                return known;
            json::Value answers;
            std::string error;
            if (!json::Value::Parse(*data, answers, error) || !answers.IsArray())
                return false;
            std::string text;
            for (size_t i = 0; i < 4; i++) {
                if (i > 0)
                    text += '\n';
                if (i < answers.array.size() && answers.array[i].IsString())
                    text += answers.array[i].string;
            }
            return SendSignText(request.x, request.y, request.z, request.front, text);
        }
        ModalFormResponsePacket p;
        p.formId = id;
        if (data) {
            p.hasResponseData = true;
            p.data = *data;
            p.hasCancelReason = false;
        } else {
            p.hasResponseData = false;
            p.hasCancelReason = true;
            p.cancelReason = busy ? ModalFormResponsePacketCancelReason::Busy
                                  : ModalFormResponsePacketCancelReason::Closed;
        }
        return Send(p);
    }

    bool GameSession::SendServerSettingsRequest() {
        ServerSettingsRequestPacket p;
        return Send(p);
    }

    std::vector<GameSession::BossBar> GameSession::BossBars() const {
        if (IsJava() && !IsJava1122()) {
            // 1.8.9 has no boss bar packet: RenderWither / RenderDragon call
            // BossStatus.setBossStatus for the boss being rendered (servers keep an invisible
            // wither in front of the player). Its health fraction and display name are shown.
            std::vector<BossBar> out;
            const auto me = GetPose();
            double best = 1e18;
            BossBar bar;
            entities.Visit([&](const entity::Entity& e) {
                const bool wither = e.type == "minecraft:wither", dragon = e.type == "minecraft:ender_dragon";
                if (!wither && !dragon)
                    return;
                const double dx = e.pos.x - me.x, dy = e.pos.y - me.y, dz = e.pos.z - me.z,
                             d = dx * dx + dy * dy + dz * dz;
                if (d > best || d > 256.0 * 256.0)
                    return;
                best = d;
                float max = wither ? 300.0f : 200.0f;
                if (const auto it = e.attributes.find("minecraft:health");
                    it != e.attributes.end() && it->second.max > 0)
                    max = it->second.max;
                const float health = e.health >= 0 ? e.health : max;
                bar.id = static_cast<int64_t>(e.runtimeId);
                bar.title = e.nameTag.empty() ? std::string(wither ? "Wither" : "Ender Dragon")
                                              : java::LegacyDisplayText(e.nameTag);
                bar.progress = std::clamp(health / max, 0.0f, 1.0f);
                bar.color = 0; // the 1.8 bar is pink
            });
            if (best < 1e18)
                out.push_back(std::move(bar));
            return out;
        }
        std::lock_guard<std::mutex> lk(serverUi.mutex);
        return serverUi.bossBars;
    }

    bool GameSession::TakeToast(ServerToast& out) {
        std::lock_guard<std::mutex> lk(serverUi.mutex);
        if (serverUi.toasts.empty())
            return false;
        out = std::move(serverUi.toasts.front());
        serverUi.toasts.pop_front();
        return true;
    }

    bool GameSession::TakePickItemNotice(GuiDataState::Notice& out) {
        std::lock_guard lock(serverUi.mutex);
        return serverUi.guiData.TakeNotice(out);
    }

    GuiDataState::Flash GameSession::PickItemFlash() const {
        std::lock_guard lock(serverUi.mutex);
        return serverUi.guiData.GetFlash();
    }

    void GameSession::TickServerGui() {
        std::lock_guard lock(serverUi.mutex);
        serverUi.guiData.Tick();
    }

    void GameSession::ResetServerGui() {
        std::lock_guard lock(serverUi.mutex);
        serverUi.guiData.Clear();
        serverUi.openBook.reset();
        serverUi.pendingDdui.clear();
        serverUi.openDdui.clear();
        serverUi.dduiState.Clear();
        serverUi.inventoryUiOptions = {};
        serverUi.furnaceUiOptions = {};
    }

    GameSession::InventoryUiOptions GameSession::GetInventoryUiOptions() const {
        std::lock_guard lock(serverUi.mutex);
        return serverUi.inventoryUiOptions;
    }

    GameSession::FurnaceUiOptions GameSession::GetFurnaceUiOptions(int type) const {
        std::lock_guard lock(serverUi.mutex);
        return type >= 1 && type <= 3 ? serverUi.furnaceUiOptions[static_cast<size_t>(type - 1)]
                                      : FurnaceUiOptions{};
    }

    std::shared_ptr<const GameSession::ScoreboardView> GameSession::ScoreboardSnapshot() const {
        std::lock_guard<std::mutex> lk(serverUi.mutex);
        return serverUi.scoreboardCache.Get([this] {
            ScoreboardView view;
            std::string activeObjective = serverUi.sidebarObjective;
            if (IsJava()) {
                if (const auto* team = javaPlay.teams.Find(playerName);
                    team && team->color >= 0 && team->color <= 15) {
                    const auto& colored = javaPlay.displayObjectives[3 + team->color];
                    if (!colored.empty())
                        activeObjective = colored;
                }
            }
            if (activeObjective.empty())
                return view;
            const auto obj = serverUi.objectives.find(activeObjective);
            if (obj == serverUi.objectives.end())
                return view;
            view.visible = true;
            view.title = IsJava() ? java::LegacyDisplayText(obj->second.display) : obj->second.display;
            view.descending = obj->second.sortOrder == 1;
            for (const auto& [key, value] : serverUi.scoreValues) {
                if (key.objective != activeObjective || (IsJava() && value.name.starts_with('#')))
                    continue;
                ScoreRow row;
                row.name =
                    IsJava() ? java::LegacyDisplayText(javaPlay.teams.FormatSidebar(value.name)) : value.name;
                row.score = value.score;
                row.order = key.id;
                view.rows.push_back(std::move(row));
            }
            std::ranges::stable_sort(view.rows, [&](const ScoreRow& a, const ScoreRow& b) {
                if (a.score != b.score)
                    return view.descending ? a.score > b.score : a.score < b.score;
                if (IsJava()) {
                    const auto raw = [&](int64_t id) -> std::string_view {
                        auto it = serverUi.scoreValues.find({activeObjective, id});
                        return it == serverUi.scoreValues.end() ? std::string_view{}
                                                                : std::string_view(it->second.name);
                    };
                    const auto l = raw(a.order), r = raw(b.order);
                    return std::lexicographical_compare(l.begin(), l.end(), r.begin(), r.end(),
                                                        [](unsigned char x, unsigned char y) {
                                                            return std::tolower(x) < std::tolower(y);
                                                        });
                }
                return a.order < b.order;
            });
            if (view.rows.size() > 15)
                view.rows.resize(15);
            return view;
        });
    }

    void bedrock::Handlers::BindServerUi(GameSession& game) {
        game.On<ClientboundDataStorePacket>([&game](const ClientboundDataStorePacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard lock(uiState.mutex);
            for (const auto& e : p.updates) {
                switch (e.changeType) {
                case DataStoreChangeEntryChangeType::Change:
                    uiState.dduiState.SetVariable(e.variableName, e.updateCount, StoreValue(e.newValue));
                    break;
                case DataStoreChangeEntryChangeType::Update:
                    uiState.dduiState.SetVariable(e.variableName, e.updateCount, StoreValue(e.value));
                    break;
                case DataStoreChangeEntryChangeType::Removal:
                    uiState.dduiState.RemoveVariable(e.variableName);
                    break;
                }
            }
        });
        game.On<ClientboundDataDrivenUiShowScreenPacket>(
            [&game](const ClientboundDataDrivenUiShowScreenPacket& p) {
                auto& uiState = game.serverUi;

                bool busy = false;
                {
                    std::lock_guard lock(uiState.mutex);
                    if (uiState.openDdui.contains(p.formId))
                        return;
                    busy = uiState.openDdui.size() >= 16;
                    if (!busy) {
                        uiState.openDdui.insert(p.formId);
                        uiState.pendingDdui.push_back({p.screenId, p.formId, p.dataInstanceId});
                    }
                }
                if (busy) {
                    ServerboundDataDrivenScreenClosedPacket reply;
                    reply.formId = p.formId;
                    reply.closeReason = "UserBusy";
                    game.Send(reply);
                }
            });
        game.On<ClientboundDataDrivenUiCloseScreenPacket>(
            [&game](const ClientboundDataDrivenUiCloseScreenPacket& p) {
                auto& uiState = game.serverUi;

                if (p.formId) {
                    game.CloseDduiScreen(*p.formId, "ProgrammaticClose");
                    return;
                }
                {
                    std::lock_guard lock(uiState.mutex);
                    uiState.openDdui.clear();
                    uiState.pendingDdui.clear();
                }
                ServerboundDataDrivenScreenClosedPacket reply;
                reply.closeReason = "ProgrammaticCloseAll";
                game.Send(reply);
            });
        game.On<ClientboundDataDrivenUiReloadPacket>([&game](const ClientboundDataDrivenUiReloadPacket&) {
            auto& uiState = game.serverUi;

            // Invalidate visible snapshots. Ore UI resource reloading requires its own renderer.
            std::lock_guard lock(uiState.mutex);
            uiState.pendingDdui.clear();
            uiState.openDdui.clear();
            uiState.dduiState.Clear();
        });
        game.On<PlayerLocationPacket>([&game](const PlayerLocationPacket& p) {
            std::optional<glm::vec3> position;
            if (p.type == PlayerLocationPacketType::Coordinates) {
                if (!p.position)
                    return;
                if (!std::isfinite(p.position->x) || !std::isfinite(p.position->y) ||
                    !std::isfinite(p.position->z)) {
                    game.lastError = "Invalid PlayerLocation coordinates";
                    game.SetDisconnectInfo(static_cast<int>(DisconnectFailReason::BadPacket), game.lastError,
                                           false);
                    game.state = GameSession::State::Failed;
                    return;
                }
                position = glm::vec3{p.position->x, p.position->y, p.position->z};
            } else if (p.type != PlayerLocationPacketType::TypeHide) {
                return;
            }
            std::lock_guard lock(game.serverUi.locatorMutex);
            game.serverUi.trackedPlayerLocations[p.entityUniqueId] = position;
        });

        game.On<GuiDataPickItemPacket>([&game](const GuiDataPickItemPacket& p) {
            const std::string name = i18n::Tr(p.itemName);
            std::lock_guard lock(game.serverUi.mutex);
            game.serverUi.guiData.Pick(name, p.itemEffects, p.hotbarSlot);
        });

        game.On<SetPlayerInventoryOptionsPacket>([&game](const SetPlayerInventoryOptionsPacket& p) {
            auto& uiState = game.serverUi;

            if (game.GetRuntimeId() == 0)
                return;
            std::lock_guard lock(uiState.mutex);
            uiState.inventoryUiOptions = {static_cast<int32_t>(p.leftTab),
                                          static_cast<int32_t>(p.rightTab),
                                          p.filtering,
                                          static_cast<int32_t>(p.layout),
                                          static_cast<int32_t>(p.craftingLayout),
                                          uiState.inventoryUiOptions.serial + 1};
        });

        game.On<SetPlayerFurnaceOptionsPacket>([&game](const SetPlayerFurnaceOptionsPacket& p) {
            if (game.GetRuntimeId() == 0)
                return;
            const int type = static_cast<int>(p.furnaceType);
            if (type < 1 || type > 3)
                return;
            std::lock_guard lock(game.serverUi.mutex);
            auto& options = game.serverUi.furnaceUiOptions[static_cast<size_t>(type - 1)];
            options = {p.furnaceOptions.leftFurnaceTab, p.furnaceOptions.filtering, p.furnaceOptions.layout,
                       options.serial + 1};
        });

        game.On<ModalFormRequestPacket>([&game](const ModalFormRequestPacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard<std::mutex> lk(uiState.mutex);
            uiState.pendingForms.push_back({p.formId, p.data});
            if (uiState.pendingForms.size() > 16)
                uiState.pendingForms.pop_front();
        });

        game.On<ClientboundCloseFormPacket>([&game](const ClientboundCloseFormPacket&) {
            std::lock_guard lock(game.serverUi.mutex);
            game.serverUi.CloseFormsLocked();
        });

        game.On<ServerSettingsResponsePacket>([&game](const ServerSettingsResponsePacket& p) {
            std::lock_guard<std::mutex> lk(game.serverUi.mutex);
            game.serverUi.pendingForms.push_back({p.formId, p.data});
        });

        game.On<BossEventPacket>([&game](const BossEventPacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard<std::mutex> lk(uiState.mutex);
            auto it = std::ranges::find_if(uiState.bossBars, [&](const session::BossBar& b) {
                return b.id == p.targetEntityId;
            });
            switch (p.type) {
            case BossEventPacketType::ShowBar: {
                session::BossBar bar;
                bar.id = p.targetEntityId;
                bar.title = p.title;
                bar.progress = std::clamp(p.progress, 0.0f, 1.0f);
                bar.color = static_cast<uint8_t>(p.color);
                bar.overlay = static_cast<uint8_t>(p.overlay);
                if (it != uiState.bossBars.end())
                    *it = bar;
                else
                    uiState.bossBars.push_back(bar);
                break;
            }
            case BossEventPacketType::HideBar:
                if (it != uiState.bossBars.end())
                    uiState.bossBars.erase(it);
                break;
            case BossEventPacketType::SetBarProgress:
                if (it != uiState.bossBars.end())
                    it->progress = std::clamp(p.progress, 0.0f, 1.0f);
                break;
            case BossEventPacketType::SetBarTitle:
                if (it != uiState.bossBars.end())
                    it->title = p.title;
                break;
            case BossEventPacketType::UpdateProperties:
                if (it != uiState.bossBars.end()) {
                    it->progress = std::clamp(p.progress, 0.0f, 1.0f);
                    it->color = static_cast<uint8_t>(p.color);
                    it->overlay = static_cast<uint8_t>(p.overlay);
                }
                break;
            case BossEventPacketType::Texture:
                if (it != uiState.bossBars.end()) {
                    it->color = static_cast<uint8_t>(p.color);
                    it->overlay = static_cast<uint8_t>(p.overlay);
                }
                break;
            default:
                break;
            }
        });

        game.On<SetDisplayObjectivePacket>([&game](const SetDisplayObjectivePacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard<std::mutex> lk(uiState.mutex);
            uiState.scoreboardCache.Invalidate();
            session::ServerUiState::Objective& o = uiState.objectives[p.objectiveName];
            o.name = p.objectiveName;
            o.display = p.displayName;
            o.sortOrder = p.sortOrder;
            if (p.displaySlot == "sidebar")
                uiState.sidebarObjective = p.objectiveName;
        });

        game.On<RemoveObjectivePacket>([&game](const RemoveObjectivePacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard<std::mutex> lk(uiState.mutex);
            uiState.scoreboardCache.Invalidate();
            uiState.objectives.erase(p.objectiveName);
            if (uiState.sidebarObjective == p.objectiveName)
                uiState.sidebarObjective.clear();
            for (auto it = uiState.scoreValues.begin(); it != uiState.scoreValues.end();)
                it = it->first.objective == p.objectiveName ? uiState.scoreValues.erase(it) : std::next(it);
        });

        game.On<SetScoreboardIdentityPacket>([&game](const SetScoreboardIdentityPacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard<std::mutex> lk(uiState.mutex);
            for (const auto& e : p.entries) {
                if (p.action == SetScoreboardIdentityPacketAction::RegisterIdentity && e.entityUniqueId)
                    uiState.scoreIdentities[e.scoreboardId] = *e.entityUniqueId;
                else
                    uiState.scoreIdentities.erase(e.scoreboardId);
            }
        });

        game.On<SetScorePacket>([&game](const SetScorePacket& p) {
            auto& uiState = game.serverUi;

            // Fake-player sidebar rows (including timers) need no roster
            // copy. Keep the original lock ordering for real identities.
            using Type = SetScorePacketEntriesEntryEntryType;
            const bool needsPlayers = std::ranges::any_of(p.entries, [](const auto& e) {
                return e.entryType != Type::Remove && e.entryType != Type::FakePlayer;
            });
            const std::vector<session::TabPlayer> players =
                needsPlayers ? game.PlayerList() : std::vector<session::TabPlayer>{};
            std::lock_guard<std::mutex> lk(uiState.mutex);
            uiState.scoreboardCache.Invalidate();
            for (const auto& e : p.entries) {
                const std::string objective = e.objectiveName ? *e.objectiveName : e.objectiveName2;
                session::ServerUiState::ScoreKey key{objective, e.scoreboardId};
                if (e.entryType == SetScorePacketEntriesEntryEntryType::Remove) {
                    uiState.scoreValues.erase(key);
                    continue;
                }
                session::ServerUiState::ScoreValue v;
                v.score = e.score;
                v.entity = e.entityUniqueId;
                if (e.entryType == SetScorePacketEntriesEntryEntryType::FakePlayer) {
                    v.name = e.customName;
                } else {
                    int64_t uid = e.entityUniqueId;
                    if (const auto id = uiState.scoreIdentities.find(e.scoreboardId);
                        id != uiState.scoreIdentities.end())
                        uid = id->second;
                    for (const session::TabPlayer& tp : players)
                        if (tp.uid == uid) {
                            v.name = tp.name;
                            break;
                        }
                    if (v.name.empty())
                        v.name = e.customName;
                }
                uiState.scoreValues[key] = std::move(v);
            }
        });

        game.On<ToastRequestPacket>([&game](const ToastRequestPacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard<std::mutex> lk(uiState.mutex);
            uiState.toasts.push_back({p.title, p.message});
            if (uiState.toasts.size() > 8)
                uiState.toasts.pop_front();
        });

        game.On<UpdateClientInputLocksPacket>([&game](const UpdateClientInputLocksPacket& p) {
            game.playerState.inputLocks = p.locks;
        });

        game.On<SetHealthPacket>([&game](const SetHealthPacket& p) {
            std::lock_guard<std::mutex> lk(game.playerState.attrMutex);
            game.playerState.ownAttributes["minecraft:health"] = static_cast<float>(p.health);
        });

        game.On<SetHudPacket>([&game](const SetHudPacket& p) {
            uint32_t mask = 0;
            if (p.visibility == SetHudPacketVisibility::Hide)
                for (const auto& e : p.elements)
                    mask |= 1u << (static_cast<uint32_t>(e) & 31);
            game.serverUi.hiddenHud = mask;
        });
    }
}

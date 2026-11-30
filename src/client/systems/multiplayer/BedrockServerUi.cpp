#include "client/systems/multiplayer/BedrockSession.hpp"
#include "client/systems/i18n/Lang.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>

namespace perlin {
    using namespace proto;

    namespace {
        json::Value StoreValue(const DataStorePropertyValue& v, unsigned depth = 0) {
            if (depth >= 64) return {};
            if (auto x = std::get_if<bool>(&v.value)) return json::Value(*x);
            if (auto x = std::get_if<int64_t>(&v.value)) return json::Value(static_cast<double>(*x));
            if (auto x = std::get_if<std::string>(&v.value)) return json::Value(*x);
            if (auto x = std::get_if<std::vector<DataStoreMapEntry>>(&v.value)) {
                auto result = json::Value::MakeObject();
                for (const auto& e : *x) result.Set(e.key, StoreValue(e.value, depth + 1));
                return result;
            }
            return {};
        }
    }

    bool BedrockSession::TakeDduiScreen(ui::DduiScreen& out) {
        std::lock_guard lock(serverUiMutex);
        if (pendingDdui.empty()) return false;
        out = std::move(pendingDdui.front());
        pendingDdui.pop_front();
        return true;
    }
    bool BedrockSession::ReadDduiScreen(const ui::DduiScreen& screen, json::Value& out, uint64_t& revision) const {
        std::lock_guard lock(serverUiMutex);
        const auto* value = dduiState.Read(screen.StoreName(), "modalForm");
        if (!value || !value->IsObject() || !openDdui.contains(screen.formId)) return false;
        if (revision != dduiState.Revision()) out = *value;
        revision = dduiState.Revision();
        return true;
    }
    bool BedrockSession::DduiScreenIsOpen(uint32_t id) const {
        std::lock_guard lock(serverUiMutex);
        return openDdui.contains(id);
    }
    bool BedrockSession::SendDduiUpdate(const ui::DduiScreen& screen, const std::string& path, const json::Value& value) {
        ServerboundDataStorePacket p;
        p.name = screen.StoreName(); p.property = "modalForm"; p.path = path;
        if (value.IsBool()) { p.dataType = ServerboundDataStorePacketDataType::Bool; p.data = value.boolean; }
        else if (value.IsNumber() && std::isfinite(value.number)) { p.dataType = ServerboundDataStorePacketDataType::Double; p.data = value.number; }
        else if (value.IsString()) { p.dataType = ServerboundDataStorePacketDataType::String; p.data = value.string; }
        else return false;
        {
            std::lock_guard lock(serverUiMutex);
            if (!openDdui.contains(screen.formId)) return false;
            const auto v = dduiState.Next(p.name, p.property, p.path);
            if (!v) return false;
            const auto* root = dduiState.Read(p.name, p.property);
            const auto* previous = root ? ui::DduiState::At(*root, path) : nullptr;
            if (!previous || previous->type != value.type) return false;
            p.updateCount = v->property; p.pathUpdateCount = v->path;
        }
        if (!Send(p)) return false;
        // Do not hold the state lock during transport callbacks. A newer server
        // revision received in the meantime wins over the optimistic write.
        std::lock_guard lock(serverUiMutex);
        if (!openDdui.contains(screen.formId)) return false;
        dduiState.Update(p.name, p.property, p.path, {p.updateCount, p.pathUpdateCount}, value);
        return true;
    }
    bool BedrockSession::CloseDduiScreen(uint32_t id, const std::string& reason) {
        {
            std::lock_guard lock(serverUiMutex);
            if (!openDdui.erase(id)) return false;
            std::erase_if(pendingDdui, [&](const auto& s) { return s.formId == id; });
        }
        ServerboundDataDrivenScreenClosedPacket p;
        p.formId = id; p.closeReason = reason;
        return Send(p);
    }

    bool BedrockSession::TakeServerForm(ServerForm& out) {
        std::lock_guard<std::mutex> lk(serverUiMutex);
        if (pendingForms.empty())
            return false;
        out = std::move(pendingForms.front());
        pendingForms.pop_front();
        if (out.serverRevision && !ServerFormClosed(*out.serverRevision))
            activeServerForm = true;
        return true;
    }

    void BedrockSession::SetModalFormUiBusy(bool busy) {
        std::vector<uint32_t> rejected;
        {
            std::lock_guard lock(serverUiMutex);
            if (modalFormUiBusy == busy)
                return;
            modalFormUiBusy = busy;
            if (busy) {
                std::erase_if(pendingForms, [&](const ServerForm& form) {
                    if (!form.modalRequest)
                        return false;
                    rejected.push_back(form.id);
                    return true;
                });
            }
        }
        for (const uint32_t id : rejected)
            SendFormResponse(id, nullptr, true);
    }

    void BedrockSession::FinishServerForm(uint32_t revision) {
        std::lock_guard lock(serverUiMutex);
        if (!ServerFormClosed(revision))
            activeServerForm = false;
    }

    bool BedrockSession::SendSignFormResponse(uint32_t id, const std::string* data) {
        SignEditRequest request;
        {
            std::lock_guard<std::mutex> lk(serverUiMutex);
            const auto it = signForms.find(id);
            if (it == signForms.end())
                return false;
            request = it->second;
            signForms.erase(it);
        }
        if (!data)
            return true;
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

    bool BedrockSession::SendFormResponse(uint32_t id, const std::string* data, bool busy) {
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

    bool BedrockSession::SendServerSettingsRequest() {
        if (runtimeId == 0 || state != State::InGame)
            return false;
        ServerSettingsRequestPacket p;
        return Send(p);
    }

    bool BedrockSession::HasServerSettingsForm() const {
        std::lock_guard lock(serverUiMutex);
        return serverSettingsForm && !serverSettingsForm->json.empty();
    }

    bool BedrockSession::QueueServerSettingsForm() {
        std::lock_guard lock(serverUiMutex);
        if (!serverSettingsForm || serverSettingsForm->json.empty())
            return false;
        pendingForms.push_front(*serverSettingsForm);
        return true;
    }

    std::vector<BedrockSession::BossBar> BedrockSession::BossBars() const {
        std::lock_guard<std::mutex> lk(serverUiMutex);
        return bossBars;
    }

    bool BedrockSession::TakeToast(ServerToast& out) {
        std::lock_guard<std::mutex> lk(serverUiMutex);
        if (toasts.empty())
            return false;
        out = std::move(toasts.front());
        toasts.pop_front();
        return true;
    }

    bool BedrockSession::TakePickItemNotice(GuiDataState::Notice& out) {
        std::lock_guard lock(serverUiMutex);
        return guiData.TakeNotice(out);
    }

    GuiDataState::Flash BedrockSession::PickItemFlash() const {
        std::lock_guard lock(serverUiMutex);
        return guiData.GetFlash();
    }

    void BedrockSession::TickServerGui() {
        std::lock_guard lock(serverUiMutex);
        guiData.Tick();
    }

    void BedrockSession::ResetServerGui() {
        std::lock_guard lock(serverUiMutex);
        guiData.Clear();
        serverSettingsForm.reset();
        modalFormUiBusy = false;
        pendingDdui.clear();
        openDdui.clear();
        dduiState.Clear();
        inventoryUiOptions = {};
        furnaceUiOptions = {};
        bossBars.clear();
        displayObjectives.clear();
        objectives.clear();
        scoreValues.clear();
        scoreIdentities.clear();
    }

    BedrockSession::InventoryUiOptions BedrockSession::GetInventoryUiOptions() const {
        std::lock_guard lock(serverUiMutex);
        return inventoryUiOptions;
    }

    BedrockSession::FurnaceUiOptions BedrockSession::GetFurnaceUiOptions(int type) const {
        std::lock_guard lock(serverUiMutex);
        return type >= 1 && type <= 3 ? furnaceUiOptions[static_cast<size_t>(type - 1)]
                                    : FurnaceUiOptions{};
    }

    BedrockSession::ScoreboardView BedrockSession::Scoreboard() const {
        ScoreboardView view;
        std::lock_guard<std::mutex> lk(serverUiMutex);
        const auto sidebar = displayObjectives.find("sidebar");
        if (sidebar == displayObjectives.end())
            return view;
        const auto obj = objectives.find(sidebar->second.name);
        if (obj == objectives.end())
            return view;
        view.visible = true;
        view.title = obj->second;
        view.descending = sidebar->second.sortOrder == 1;
        for (const auto& [key, value] : scoreValues) {
            if (key.objective != obj->first)
                continue;
            ScoreRow row;
            row.name = value.name;
            row.score = value.score;
            row.order = key.id;
            view.rows.push_back(std::move(row));
        }
        std::ranges::stable_sort(view.rows, [&](const ScoreRow& a, const ScoreRow& b) {
            if (a.score != b.score)
                return view.descending ? a.score > b.score : a.score < b.score;
            return a.order < b.order;
        });
        if (view.rows.size() > 15)
            view.rows.resize(15);
        return view;
    }

    void BedrockSession::EraseScoreboardObjective(const std::string& name) {
        objectives.erase(name);
        std::erase_if(scoreValues, [&](const auto& score) {
            return score.first.objective == name;
        });
    }

    void BedrockSession::RegisterServerUiHandlers() {
        On<ClientboundDataStorePacket>([this](const ClientboundDataStorePacket& p) {
            std::lock_guard lock(serverUiMutex);
            for (const auto& e : p.updates) {
                switch (e.changeType) {
                case DataStoreChangeEntryChangeType::Change:
                    dduiState.Change(e.name, e.property, e.updateCount, StoreValue(e.newValue));
                    break;
                case DataStoreChangeEntryChangeType::Removal:
                    dduiState.Remove(e.name, e.property);
                    break;
                case DataStoreChangeEntryChangeType::Update: {
                    json::Value v;
                    if (auto x = std::get_if<double>(&e.data)) v = json::Value(*x);
                    else if (auto x = std::get_if<bool>(&e.data)) v = json::Value(*x);
                    else if (auto x = std::get_if<std::string>(&e.data)) v = json::Value(*x);
                    else break;
                    dduiState.Update(e.name, e.property, e.path, {e.updateCount, e.pathUpdateCount}, std::move(v));
                    break;
                }
                }
            }
        });
        On<ClientboundDataDrivenUiShowScreenPacket>([this](const ClientboundDataDrivenUiShowScreenPacket& p) {
            bool busy = false;
            {
                std::lock_guard lock(serverUiMutex);
                if (openDdui.contains(p.formId)) return;
                busy = openDdui.size() >= 16;
                if (!busy) {
                    openDdui.insert(p.formId);
                    pendingDdui.push_back({p.screenId, p.formId, p.dataInstanceId});
                }
            }
            if (busy) {
                ServerboundDataDrivenScreenClosedPacket reply;
                reply.formId = p.formId; reply.closeReason = "UserBusy"; Send(reply);
            }
        });
        On<ClientboundDataDrivenUiCloseScreenPacket>([this](const ClientboundDataDrivenUiCloseScreenPacket& p) {
            if (p.formId) { CloseDduiScreen(*p.formId, "ProgrammaticClose"); return; }
            {
                std::lock_guard lock(serverUiMutex);
                openDdui.clear(); pendingDdui.clear();
            }
            ServerboundDataDrivenScreenClosedPacket reply;
            reply.closeReason = "ProgrammaticCloseAll"; Send(reply);
        });
        On<ClientboundDataDrivenUiReloadPacket>([this](const ClientboundDataDrivenUiReloadPacket&) {
            // Invalidate visible snapshots. Ore UI resource reloading requires its own renderer.
            std::lock_guard lock(serverUiMutex);
            pendingDdui.clear(); openDdui.clear(); dduiState.Clear();
        });
        On<PlayerLocationPacket>([this](const PlayerLocationPacket& p) {
            std::optional<glm::vec3> position;
            if (p.type == PlayerLocationPacketType::Coordinates) {
                if (!p.position)
                    return;
                if (!std::isfinite(p.position->x) || !std::isfinite(p.position->y) ||
                    !std::isfinite(p.position->z)) {
                    lastError = "Invalid PlayerLocation coordinates";
                    SetDisconnectInfo(static_cast<int>(DisconnectFailReason::BadPacket), lastError, false);
                    state = State::Failed;
                    return;
                }
                position = glm::vec3{p.position->x, p.position->y, p.position->z};
            } else if (p.type != PlayerLocationPacketType::TypeHide) {
                return;
            }
            if (GetRuntimeId() == 0)
                return;
            std::lock_guard lock(locatorMutex);
            trackedPlayerLocations[p.entityUniqueId] = position;
        });

        On<GuiDataPickItemPacket>([this](const GuiDataPickItemPacket& p) {
            if (runtimeId == 0)
                return;
            const std::string name = i18n::Tr(p.itemName);
            std::lock_guard lock(serverUiMutex);
            guiData.Pick(name, p.itemEffects, p.hotbarSlot);
        });

        On<SetPlayerInventoryOptionsPacket>([this](const SetPlayerInventoryOptionsPacket& p) {
            if (GetRuntimeId() == 0)
                return;
            std::lock_guard lock(serverUiMutex);
            inventoryUiOptions = {static_cast<int32_t>(p.leftTab), static_cast<int32_t>(p.rightTab),
                                  p.filtering, static_cast<int32_t>(p.layout),
                                  static_cast<int32_t>(p.craftingLayout), inventoryUiOptions.serial + 1};
        });

        On<SetPlayerFurnaceOptionsPacket>([this](const SetPlayerFurnaceOptionsPacket& p) {
            if (GetRuntimeId() == 0)
                return;
            const int type = static_cast<int>(p.furnaceType);
            if (type < 1 || type > 3)
                return;
            std::lock_guard lock(serverUiMutex);
            auto& options = furnaceUiOptions[static_cast<size_t>(type - 1)];
            options = {p.furnaceOptions.leftFurnaceTab, p.furnaceOptions.filtering,
                       p.furnaceOptions.layout, options.serial + 1};
        });

        On<ModalFormRequestPacket>([this](const ModalFormRequestPacket& p) {
            {
                std::lock_guard lock(serverUiMutex);
                if (runtimeId != 0 && state == State::InGame && !modalFormUiBusy) {
                    pendingForms.push_back({.id = p.formId, .json = p.data,
                                            .serverRevision = serverFormRevision.load(), .modalRequest = true});
                    if (pendingForms.size() > 16)
                        pendingForms.pop_front();
                    return;
                }
            }
            SendFormResponse(p.formId, nullptr, true);
        });

        On<ClientboundCloseFormPacket>([this](const ClientboundCloseFormPacket&) {
            std::lock_guard lock(serverUiMutex);
            if (!activeServerForm)
                return;
            std::erase_if(pendingForms, [](const ServerForm& form) { return form.serverRevision.has_value(); });
            activeServerForm = false;
            ++serverFormRevision;
        });

        On<ServerSettingsResponsePacket>([this](const ServerSettingsResponsePacket& p) {
            std::lock_guard lock(serverUiMutex);
            serverSettingsForm = ServerForm{.id = p.formId, .json = p.data};
        });

        On<BossEventPacket>([this](const BossEventPacket& p) {
            if (state != State::InGame || runtimeId == 0 ||
                (!Initialized() && p.type != BossEventPacketType::HideBar))
                return;
            entity::Entity target;
            if ((uniqueId == 0 || p.targetEntityId != uniqueId) && !entities.FindUnique(p.targetEntityId, target))
                return;
            std::optional<BossEventPacket> reply;
            {
                std::lock_guard<std::mutex> lk(serverUiMutex);
                auto it = std::ranges::find(bossBars, p.targetEntityId, &BossBar::id);
                switch (p.type) {
                case BossEventPacketType::ShowBar: {
                    BossBar bar;
                    bar.id = p.targetEntityId;
                    bar.title = p.title;
                    bar.progress = std::clamp(p.progress, 0.0f, 1.0f);
                    bar.color = static_cast<uint8_t>(p.color);
                    bar.overlay = static_cast<uint8_t>(p.overlay);
                    if (it != bossBars.end())
                        *it = std::move(bar);
                    else {
                        bossBars.push_back(std::move(bar));
                        reply.emplace();
                        reply->type = BossEventPacketType::RegisterPlayer;
                        reply->title = p.title;
                        reply->filteredTitle = p.filteredTitle;
                    }
                    break;
                }
                case BossEventPacketType::HideBar:
                    if (it != bossBars.end()) {
                        bossBars.erase(it);
                        reply.emplace();
                        reply->type = BossEventPacketType::UnregisterPlayer;
                    }
                    break;
                case BossEventPacketType::SetBarProgress:
                    if (it != bossBars.end())
                        it->progress = std::clamp(p.progress, 0.0f, 1.0f);
                    break;
                case BossEventPacketType::SetBarTitle:
                    if (it != bossBars.end())
                        it->title = p.title;
                    break;
                case BossEventPacketType::UpdateProperties:
                    if (it != bossBars.end()) {
                        it->progress = std::clamp(p.progress, 0.0f, 1.0f);
                        it->color = static_cast<uint8_t>(p.color);
                        it->overlay = static_cast<uint8_t>(p.overlay);
                    }
                    break;
                case BossEventPacketType::Texture:
                    if (it != bossBars.end()) {
                        it->color = static_cast<uint8_t>(p.color);
                        it->overlay = static_cast<uint8_t>(p.overlay);
                    }
                    break;
                default:
                    break;
                }
            }
            if (reply) {
                reply->targetEntityId = p.targetEntityId;
                reply->color = BossEventPacketColor::Blue;
                Send(*reply);
            }
        });

        On<SetDisplayObjectivePacket>([this](const SetDisplayObjectivePacket& p) {
            std::lock_guard<std::mutex> lk(serverUiMutex);
            if (!p.objectiveName.empty()) {
                if (!objectives.contains(p.objectiveName) && p.criteriaName != "dummy")
                    return;
                objectives.try_emplace(p.objectiveName, p.displayName);
                displayObjectives.insert_or_assign(p.displaySlot, DisplayObjective{p.objectiveName, p.sortOrder});
                return;
            }
            const auto display = displayObjectives.find(p.displaySlot);
            if (display == displayObjectives.end())
                return;
            const std::string name = std::move(display->second.name);
            displayObjectives.erase(display);
            if (std::ranges::none_of(displayObjectives, [&](const auto& slot) {
                    return slot.second.name == name;
                })) {
                EraseScoreboardObjective(name);
            }
        });

        On<RemoveObjectivePacket>([this](const RemoveObjectivePacket& p) {
            std::lock_guard<std::mutex> lk(serverUiMutex);
            std::erase_if(displayObjectives, [&](const auto& slot) {
                return slot.second.name == p.objectiveName;
            });
            EraseScoreboardObjective(p.objectiveName);
        });

        On<SetScoreboardIdentityPacket>([this](const SetScoreboardIdentityPacket& p) {
            using Action = SetScoreboardIdentityPacketAction;
            const bool valid = std::ranges::all_of(p.entries, [&](const auto& entry) {
                if (entry.scoreboardId == 0)
                    return false;
                switch (p.action) {
                case Action::RegisterIdentity:
                    return entry.entityUniqueId && *entry.entityUniqueId != 0;
                case Action::ClearIdentity:
                    return !entry.entityUniqueId;
                }
                return false;
            });
            if (!valid) {
                lastError = "Invalid SetScoreboardIdentity record";
                SetDisconnectInfo(static_cast<int>(DisconnectFailReason::BadPacket), lastError, false);
                state = State::Failed;
                return;
            }
            std::lock_guard<std::mutex> lk(serverUiMutex);
            for (const auto& entry : p.entries) {
                if (p.action == Action::RegisterIdentity)
                    scoreIdentities[entry.scoreboardId] = *entry.entityUniqueId;
                else
                    scoreIdentities.erase(entry.scoreboardId);
            }
        });

        On<SetScorePacket>([this](const SetScorePacket& p) {
            const std::vector<TabPlayer> players = PlayerList();
            std::lock_guard<std::mutex> lk(serverUiMutex);
            for (const auto& e : p.entries) {
                if (e.entryType == SetScorePacketEntriesEntryEntryType::Remove) {
                    if (e.objectiveName) {
                        scoreValues.erase(ScoreKey{*e.objectiveName, e.scoreboardId});
                    } else {
                        std::erase_if(scoreValues, [&](const auto& value) {
                            return value.first.id == e.scoreboardId;
                        });
                    }
                    continue;
                }
                const std::string& objective = e.objectiveName ? *e.objectiveName : e.objectiveName2;
                if (!objectives.contains(objective))
                    continue;
                ScoreValue v;
                v.score = e.score;
                v.entity = e.entityUniqueId;
                if (e.entryType == SetScorePacketEntriesEntryEntryType::FakePlayer) {
                    v.name = e.customName;
                } else {
                    int64_t uid = e.entityUniqueId;
                    if (const auto id = scoreIdentities.find(e.scoreboardId); id != scoreIdentities.end())
                        uid = id->second;
                    for (const TabPlayer& tp : players)
                        if (tp.uid == uid) {
                            v.name = tp.name;
                            break;
                        }
                    if (v.name.empty())
                        v.name = e.customName;
                }
                scoreValues[ScoreKey{objective, e.scoreboardId}] = std::move(v);
            }
        });

        On<ToastRequestPacket>([this](const ToastRequestPacket& p) {
            std::lock_guard<std::mutex> lk(serverUiMutex);
            toasts.push_back({p.title, p.message});
            if (toasts.size() > 8)
                toasts.pop_front();
        });

        On<UpdateClientInputLocksPacket>([this](const UpdateClientInputLocksPacket& p) {
            if (GetRuntimeId() != 0)
                inputLocks = inputlock::FromServer(p.locks);
        });

        On<SetHealthPacket>([this](const SetHealthPacket& p) {
            if (runtimeId == 0)
                return;
            std::scoped_lock lock(attrMutex, statusMutex);
            const float health = std::clamp(static_cast<float>(p.health), 0.0f, vitals.maxHealth);
            ownAttributes["minecraft:health"] = health;
            vitals.health = health;
            vitals.known = true;
        });

        On<SetHudPacket>([this](const SetHudPacket& p) {
            uint32_t mask = 0;
            for (const Element element : p.elements) {
                const uint32_t index = static_cast<uint32_t>(element);
                if (index <= static_cast<uint32_t>(Element::ItemTextPopup))
                    mask |= uint32_t{1} << index;
            }
            if (p.visibility == SetHudPacketVisibility::Hide)
                hiddenHud.fetch_or(mask);
            else if (p.visibility == SetHudPacketVisibility::Reset)
                hiddenHud.fetch_and(~mask);
        });
    }
}

#include "client/selftest/Check.hpp"
#include "client/selftest/MovementProtocolFixtures.hpp"
#include "client/selftest/SelfTests.hpp"
#include "client/systems/multiplayer/BedrockSession.hpp"
#include "world/level/block/BlockPalette.hpp"
#include <limits>

namespace perlin::selftest {
    int ServerUiPackets() {
        Checker t("server_ui_packets_test");
        BedrockSession session;
        session.BeginReplayMode("server-ui", 7, kBedrockProtocol);
        session.SelectHotbarSlot(3);
        size_t replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        const auto inject = [&]<class P>(const P& packet) {
            session.InjectIncoming(P::kId, net::Encode(packet));
        };

        {
            BedrockSession boss;
            boss.BeginReplayMode("boss-event", 7, kBedrockProtocol);
            std::vector<proto::BossEventPacket> responses;
            boss.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
                if (id != proto::BossEventPacket::kId)
                    return;
                proto::BossEventPacket packet;
                net::ReadStream stream(body.data(), body.size());
                if (proto::Read(stream, packet) && stream.remaining() == 0)
                    responses.push_back(std::move(packet));
            });
            const auto deliver = [&]<class P>(const P& packet) {
                boss.InjectIncoming(P::kId, net::Encode(packet));
            };
            proto::AddEntityPacket dragon;
            dragon.runtimeId = 8;
            dragon.uniqueId = -18;
            dragon.entityType = "minecraft:ender_dragon";
            deliver(dragon);
            proto::BossEventPacket show;
            show.targetEntityId = dragon.uniqueId;
            show.title = "Ender Dragon";
            show.filteredTitle = "Dragon";
            show.progress = 0.5f;
            show.color = proto::BossEventPacketColor::Purple;
            show.overlay = proto::BossEventPacketOverlay::Notched10;
            deliver(show);
            t.Check(boss.BossBars().empty() && responses.empty(), "a boss bar waits for world loading to finish");
            MovementProtocolTestAccess::Initialize(boss);
            show.targetEntityId = static_cast<int64_t>(dragon.runtimeId);
            deliver(show);
            t.Check(boss.BossBars().empty() && responses.empty(), "a boss bar addresses the actor's unique ID");
            show.targetEntityId = dragon.uniqueId;
            deliver(show);
            const auto bars = boss.BossBars();
            t.Check(bars.size() == 1 && bars.front().progress == 0.5f && responses.size() == 1,
                    "showing an active boss creates one bar and registers the player");
            if (!responses.empty()) {
                const auto& reply = responses.front();
                t.Check(reply.type == proto::BossEventPacketType::RegisterPlayer &&
                            reply.targetEntityId == dragon.uniqueId && reply.title == show.title &&
                            reply.filteredTitle == show.filteredTitle && reply.progress == 0.0f &&
                            reply.color == proto::BossEventPacketColor::Blue &&
                            reply.overlay == proto::BossEventPacketOverlay::Progress,
                        "the register message copies the title and uses the native default style fields");
            }
            deliver(show);
            auto update = show;
            update.type = proto::BossEventPacketType::SetBarProgress;
            update.progress = 0.25f;
            deliver(update);
            const auto updated = boss.BossBars();
            t.Check(updated.size() == 1 && updated.front().progress == 0.25f && responses.size() == 1,
                    "repeated shows and progress updates do not register the player again");
            update.type = proto::BossEventPacketType::HideBar;
            deliver(update);
            deliver(update);
            t.Check(boss.BossBars().empty() && responses.size() == 2 &&
                        responses.back().type == proto::BossEventPacketType::UnregisterPlayer &&
                        responses.back().targetEntityId == dragon.uniqueId && responses.back().title.empty() &&
                        responses.back().filteredTitle.empty(),
                    "hiding the bar sends one unregister with the original boss ID and empty title");
            boss.SetSentTap({});
        }

        {
            BedrockSession locator;
            locator.BeginReplayMode("locator-waypoints", 0, kBedrockProtocol);
            unsigned replies = 0;
            locator.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
            using Action = proto::LocatorBarWaypointAction;
            proto::LocatorBarWaypoint entry;
            entry.groupHandle.bytes.front() = 9;
            entry.waypoint.updateFlags = 63;
            entry.waypoint.visible = true;
            entry.waypoint.worldPosition = proto::WaypointWorldPosition{{10, 20, 30}, 1};
            entry.waypoint.color = 0x56789a;
            entry.waypoint.texturePath = "textures/ui/custom_waypoint";
            entry.waypoint.iconSize = proto::Vec2F{2.0f, 3.0f};
            entry.waypoint.clientPositionAuthority = false;
            entry.waypoint.actorUniqueId = 42;
            const auto sendWaypoint = [&](Action action) {
                entry.action = action;
                const proto::LocatorBarPacket packet{{entry}};
                locator.InjectIncoming(packet.kId, net::Encode(packet));
            };

            sendWaypoint(Action::Add);
            t.Check(locator.UpdateLocatorWaypoints().empty(), "waypoints require a local player");
            locator.BeginReplayMode("locator-waypoints", 7, kBedrockProtocol);
            sendWaypoint(Action::None);
            sendWaypoint(Action::Update);
            t.Check(locator.UpdateLocatorWaypoints().empty(), "none and update do not create waypoints");
            entry.waypoint.updateFlags = 62;
            sendWaypoint(Action::Add);
            t.Check(locator.UpdateLocatorWaypoints().empty(), "add requires all six waypoint flags");
            entry.waypoint.updateFlags = 63;
            sendWaypoint(Action::Add);
            auto points = locator.UpdateLocatorWaypoints();
            t.Check(points.size() == 1 && points[0].visible && points[0].hasPosition && points[0].x == 10 &&
                        points[0].dimension == 1 && points[0].actorId == 42 && points[0].color == 0x56789a &&
                        points[0].texture == "textures/ui/custom_waypoint" &&
                        points[0].iconSize == glm::vec2(2.0f, 3.0f) && !points[0].clientPositionAuthority,
                    "add keeps all marker display fields and its actor binding");

            entry.waypoint.visible = false;
            entry.waypoint.actorUniqueId = 43;
            sendWaypoint(Action::Add);
            points = locator.UpdateLocatorWaypoints();
            t.Check(points.size() == 1 && points[0].visible && points[0].actorId == 42,
                    "a duplicate add leaves the original waypoint alone");
            entry.waypoint.updateFlags = 4 | 32;
            entry.waypoint.texturePath.reset();
            entry.waypoint.clientPositionAuthority = true;
            sendWaypoint(Action::Update);
            points = locator.UpdateLocatorWaypoints();
            t.Check(points.size() == 1 && points[0].visible && points[0].actorId == 42 &&
                        !points[0].texture && points[0].clientPositionAuthority && points[0].x == 10,
                    "update changes only flagged fields and preserves the actor selected by add");

            proto::AddEntityPacket actor;
            actor.runtimeId = 8;
            actor.uniqueId = 42;
            actor.entityType = "minecraft:pig";
            actor.position = {40, 64, 60};
            locator.InjectIncoming(actor.kId, net::Encode(actor));
            points = locator.UpdateLocatorWaypoints();
            t.Check(points.size() == 1 && points[0].x == 40 && points[0].y == 64 && points[0].z == 60 &&
                        points[0].dimension == locator.DimensionId(),
                    "client position authority follows a loaded actor in the active dimension");
            sendWaypoint(Action::Remove);
            sendWaypoint(Action::Update);
            t.Check(locator.UpdateLocatorWaypoints().empty() && replies == 0,
                    "remove erases the marker and packet 341 sends no reply");
            locator.SetSentTap({});
        }

        {
            const auto before = session.GetState();
            // The retail client has no Code Builder recipient for these Education operations.
            session.InjectIncoming(proto::CodeBuilderSourcePacket::kId, {1, 1, 0});
            session.InjectIncoming(proto::CodeBuilderSourcePacket::kId, {2, 1, 5});
            session.InjectIncoming(proto::CodeBuilderSourcePacket::kId, {3, 2, 0});
            BedrockSession::ServerForm form;
            BedrockSession::ServerToast toast;
            t.Check(session.GetState() == before && session.GetRuntimeId() == 7 && replies == 0,
                    "Education Code Builder operations leave the retail session active without replies");
            t.Check(!session.TakeServerForm(form) && !session.TakeToast(toast) && session.TakeChat().empty(),
                    "Education Code Builder operations do not put content on the retail UI");
        }

        {
            BedrockSession lesson;
            lesson.BeginReplayMode("retail-lesson", 7, kBedrockProtocol);
            const uint32_t id = proto::LessonProgressPacket::kId;
            unsigned replies = 0;
            lesson.SetSentTap([&](uint32_t, const auto&) { ++replies; });
            lesson.InjectIncoming(id, {0, 0, 3, 'l', 'a', 'b'});
            t.Check(!lesson.World().known && replies == 0, "lesson progress has no retail effect before world setup");

            proto::StartGamePacket start;
            start.runtimeEntityId = 7;
            start.playerPosition = {0, 64, 0};
            lesson.InjectIncoming(start.kId, net::Encode(start));
            replies = 0;
            for (const std::vector<uint8_t>& body : {std::vector<uint8_t>{0, 0, 3, 'l', 'a', 'b'},
                                                    {2, 0xd8, 4, 3, 'l', 'a', 'b'},
                                                    {4, 0x21, 3, 'l', 'a', 'b'},
                                                    {1, 0, 3, 'l', 'a', 'b'}})
                lesson.InjectIncoming(id, body);
            BedrockSession::ServerForm form;
            BedrockSession::ServerToast toast;
            t.Check(lesson.GetState() == BedrockSession::State::InGame && lesson.World().known && replies == 0 &&
                        !lesson.TakeServerForm(form) && !lesson.TakeToast(toast) && lesson.TakeChat().empty(),
                    "start, complete, restart and unknown lesson actions leave retail world and UI inactive");
            lesson.SetSentTap({});
        }

        {
            BedrockSession player;
            player.BeginReplayMode("death-info", 0, kBedrockProtocol);
            unsigned replies = 0;
            player.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
            const std::vector<uint8_t> cause{4, 'F', 'e', 'l', 'l', 0};
            player.InjectIncoming(proto::DeathInfoPacket::kId, cause);
            t.Check(player.DeathCause().empty() && !player.DeathPending(),
                    "death info requires a local player");

            player.BeginReplayMode("death-info", 7, kBedrockProtocol);
            player.InjectIncoming(proto::DeathInfoPacket::kId, cause);
            t.Check(player.DeathCause() == "Fell" && !player.DeathPending(),
                    "death info stores a cause without opening the death screen");

            proto::UpdateAttributesPacket health;
            health.runtimeEntityId = 7;
            proto::PlayerAttributesEntry attribute;
            attribute.name = "minecraft:health";
            attribute.max = 20.0f;
            health.attributes.push_back(attribute);
            player.InjectIncoming(health.kId, net::Encode(health));
            t.Check(player.DeathPending() && player.DeathCause() == "Fell",
                    "confirmed death can present the previously stored cause");
            player.InjectIncoming(proto::DeathInfoPacket::kId, {4, 'B', 'u', 'r', 'n', 0});
            t.Check(player.DeathPending() && player.DeathCause() == "Burn" && replies == 0,
                    "death info replaces the cause for an existing death without a network reply");
            player.SetSentTap({});
        }

        {
            BedrockSession credits;
            credits.BeginReplayMode("credits", 0, kBedrockProtocol);
            std::vector<std::vector<uint8_t>> replies;
            credits.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
                if (id == proto::ShowCreditsPacket::kId)
                    replies.push_back(body);
            });
            credits.InjectIncoming(proto::ShowCreditsPacket::kId, {7, 0});
            credits.InjectIncoming(proto::ShowCreditsPacket::kId, {0, 0});
            t.Check(!credits.TakeCreditsRequest() && !credits.SendCreditsFinished() && replies.empty(),
                    "credits require a local player");
            credits.BeginReplayMode("credits", 7, kBedrockProtocol);
            credits.InjectIncoming(proto::ShowCreditsPacket::kId, {8, 0});
            credits.InjectIncoming(proto::ShowCreditsPacket::kId, {7, 2});
            t.Check(!credits.TakeCreditsRequest(), "credits ignore another actor and incoming completion");
            credits.InjectIncoming(proto::ShowCreditsPacket::kId, {7, 0});
            t.Check(credits.TakeCreditsRequest() && !credits.TakeCreditsRequest() && replies.empty(),
                    "local credits open once and wait for the completion callback");
            t.Check(credits.SendCreditsFinished() && replies == std::vector<std::vector<uint8_t>>{{7, 2}},
                    "credits completion sends the local runtime ID and status one");
        }

        {
            BedrockSession forms;
            forms.BeginReplayMode("high-form-id", 7, 2225);
            std::vector<std::vector<uint8_t>> responses;
            forms.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
                t.Equal(id, proto::ModalFormResponsePacket::kId, "server form emits only a modal form response");
                responses.push_back(bytes);
            });
            proto::ModalFormRequestPacket request;
            request.formId = std::numeric_limits<uint32_t>::max();
            request.data = R"({"type":"form","title":"Example","content":"","buttons":[]})";
            forms.InjectIncoming(request.kId, net::Encode(request));
            BedrockSession::ServerForm form;
            t.Check(forms.TakeServerForm(form) && !form.signEditor && form.id == request.formId,
                    "server form IDs remain server-owned through the unsigned limit");
            const std::string answer = "0";
            t.Check(forms.SendFormResponse(form.id, &answer, false), "submit a high-ID server form");
            t.Check(forms.SendFormResponse(form.id, nullptr, false), "close a high-ID server form");
            t.Check(forms.SendFormResponse(form.id, nullptr, true), "decline a high-ID server form while busy");
            t.Check(responses == std::vector<std::vector<uint8_t>>{
                                     {0xff, 0xff, 0xff, 0xff, 0x0f, 1, 1, '0', 0},
                                     {0xff, 0xff, 0xff, 0xff, 0x0f, 0, 1, 0},
                                     {0xff, 0xff, 0xff, 0xff, 0x0f, 0, 1, 1}},
                    "submission, close and busy replies preserve the form ID and optional fields");
            t.Check(!forms.SendSignFormResponse(form.id, &answer),
                    "locally generated sign replies require an actual sign editor");
            forms.SetSentTap({});
        }

        {
            proto::SetTitlePacket title;
            title.type = proto::SetTitlePacketType::SetTitle;
            title.text = "Main";
            inject(title);
            const auto began = session.GetTitleText().titleAt;
            title.type = proto::SetTitlePacketType::SetDurations;
            title.fadeInTime = -1;
            title.stayTime = 100;
            title.fadeOutTime = 30;
            inject(title);
            const auto timings = session.GetTitleText();
            t.Check(timings.title == "Main" && timings.titleAt == began && timings.fadeIn == 10 &&
                        timings.stay == 100 && timings.fadeOut == 30,
                    "duration packets change the configured phases without restarting the title");

            title.type = proto::SetTitlePacketType::ActionBarMessage;
            title.text = "Bar";
            inject(title);
            title.type = proto::SetTitlePacketType::Clear;
            inject(title);
            t.Check(session.GetTitleText().title.empty() && session.GetTitleText().actionBar == "Bar",
                    "Clear removes the title but retains the action bar");
            title.type = proto::SetTitlePacketType::Reset;
            inject(title);
            t.Check(session.GetTitleText().actionBar.empty() && session.GetTitleText().Total() == 100,
                    "Reset clears the action bar and restores default durations");
        }

        {
            const std::vector<uint8_t> failed{0, 4, 'f', 'a', 'i', 'l', 4, 'c', 'a', 's', 'e'};
            const std::vector<uint8_t> passed{1, 0, 4, 'c', 'a', 's', 'e'};
            net::ReadStream stream(failed.data(), failed.size());
            proto::GameTestResultsPacket result;
            t.Check(proto::Read(stream, result) && stream.remaining() == 0 &&
                        !result.succeeded && result.error == "fail" && result.name == "case",
                    "packet 195 decodes the success flag, error and test name");
            const auto commandResult = session.LastCommandResult();
            session.InjectIncoming(result.kId, failed);
            session.InjectIncoming(result.kId, passed);
            BedrockSession::ServerToast toast;
            t.Check(session.TakeChat().empty() && !session.TakeToast(toast) &&
                        session.LastCommandResult().received == commandResult.received && replies == 0,
                    "GameTestResults does not affect chat, command output, toasts or outgoing traffic");
        }

        {
            BedrockSession command;
            proto::CommandOutputPacket output;
            output.origin.type = "Player";
            output.outputType = "AllOutput";
            output.successCount = 1;
            output.output.push_back({.messageId = "Done", .success = true});
            const auto deliver = [&] {
                command.InjectIncoming(output.kId, net::Encode(output));
            };
            deliver();
            t.Check(command.TakeChat().empty() && command.LastCommandResult().received == 0,
                    "CommandOutput waits for the local world");
            command.BeginReplayMode("command-output", 7, kBedrockProtocol);
            unsigned replies = 0;
            command.SetSentTap([&](uint32_t, const auto&) { ++replies; });
            deliver();
            t.Check(command.TakeChat() == std::vector<std::string>{"Done"} &&
                        command.LastCommandResult().received == 1 &&
                        command.LastCommandResult().output == "Done\n",
                    "a local player command result reaches chat and the command result once");
            auto truncated = net::Encode(output);
            truncated.pop_back();
            command.InjectIncoming(output.kId, truncated);
            output.origin.type = "CommandBlock";
            deliver();
            t.Check(command.TakeChat().empty() && command.LastCommandResult().received == 1,
                    "partial command results and unrelated origins have no output");
            output.origin.type = "AutomationPlayer";
            deliver();
            t.Check(command.TakeChat().empty() && command.LastCommandResult().received == 2 && replies == 0,
                    "automation command results stay out of local chat and send no reply");
            command.SetSentTap({});
        }

        {
            BedrockSession scoreboard;
            scoreboard.BeginReplayMode("display-objective", 7, kBedrockProtocol);
            int replies = 0;
            scoreboard.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
            proto::SetDisplayObjectivePacket display;
            display.displaySlot = "sidebar";
            display.objectiveName = "points";
            display.displayName = "Points";
            const auto updateDisplay = [&] {
                scoreboard.InjectIncoming(display.kId, net::Encode(display));
            };
            updateDisplay();
            t.Check(!scoreboard.Scoreboard().visible, "unregistered criteria cannot create a displayed objective");
            display.criteriaName = "dummy";
            updateDisplay();
            t.Check(scoreboard.Scoreboard().visible && scoreboard.Scoreboard().title == "Points",
                    "valid criteria create the visible objective");

            proto::SetScorePacket score;
            auto& entry = score.entries.emplace_back();
            entry.entryType = proto::SetScorePacketEntriesEntryEntryType::FakePlayer;
            entry.entryTypeName = "ChangeFakePlayer";
            entry.scoreboardId = 7;
            entry.objectiveName2 = "points";
            entry.score = 8;
            entry.customName = "row";
            scoreboard.InjectIncoming(score.kId, net::Encode(score));

            display.displaySlot = "list";
            display.displayName = "Replacement title";
            display.sortOrder = 1;
            updateDisplay();
            t.Check(!scoreboard.Scoreboard().descending, "sort order belongs to the selected display slot");
            display.displaySlot = "sidebar";
            updateDisplay();
            const auto existing = scoreboard.Scoreboard();
            t.Check(existing.title == "Points" && existing.descending && existing.rows.size() == 1,
                    "setting an existing objective updates sort order and preserves its title and scores");

            display.objectiveName.clear();
            updateDisplay();
            t.Check(!scoreboard.Scoreboard().visible, "an empty objective clears the requested display slot");
            display.objectiveName = "points";
            updateDisplay();
            t.Check(scoreboard.Scoreboard().rows.size() == 1, "another display slot retains the scores");
            display.objectiveName.clear();
            updateDisplay();
            display.displaySlot = "list";
            updateDisplay();
            display.displaySlot = "sidebar";
            display.objectiveName = "points";
            updateDisplay();
            t.Check(scoreboard.Scoreboard().title == "Replacement title" && scoreboard.Scoreboard().rows.empty(),
                    "clearing the last display deletes the previous objective and scores");
            scoreboard.ResetServerGui();
            t.Check(!scoreboard.Scoreboard().visible && replies == 0,
                    "session reset clears displayed objectives and the packet sends no reply");
        }

        {
            constexpr auto identity = proto::SetScoreboardIdentityPacket::kId;
            const auto dispatch = [&](const std::vector<uint8_t>& bytes, bool invalid) {
                BedrockSession scoreboard;
                scoreboard.BeginReplayMode("scoreboard-identity", 7, kBedrockProtocol);
                int replies = 0;
                scoreboard.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
                scoreboard.InjectIncoming(identity, bytes);
                const auto disconnect = scoreboard.GetDisconnectInfo();
                t.Check(scoreboard.GetState() == (invalid ? BedrockSession::State::Failed
                                                          : BedrockSession::State::InGame),
                        "identity packet selects the native validation path");
                t.Check(disconnect.happened == invalid && replies == 0,
                        "identity packet does not send a reply and rejects invalid records");
                if (invalid)
                    t.Equal(disconnect.reason, static_cast<int>(proto::DisconnectFailReason::BadPacket),
                            "invalid scoreboard identity reports BadPacket");
            };
            dispatch({0, 1, 2, 1, 4}, false); // Register scoreboard ID 1 with player ID 2.
            dispatch({1, 1, 2, 0}, false);    // Clear scoreboard ID 1 without a player ID.
            dispatch({0, 1, 2, 0}, true);     // Register without a player ID.
            dispatch({0, 1, 2, 1, 0}, true);  // Register with the invalid player ID.
            dispatch({1, 1, 0, 0}, true);     // Clear the invalid scoreboard ID.
            dispatch({1, 1, 2, 1, 4}, true);  // Clear with an unexpected player ID.
            dispatch({2, 1, 2, 0}, true);     // Unknown action with an entry.
            dispatch({2, 0}, false);          // Empty entry list has nothing to validate.
        }

        {
            BedrockSession modal;
            modal.BeginReplayMode("modal-form-busy", 0, kBedrockProtocol);
            std::vector<std::vector<uint8_t>> replies;
            modal.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
                if (id == proto::ModalFormResponsePacket::kId)
                    replies.push_back(body);
            });
            const auto receive = [&](uint32_t id) {
                proto::ModalFormRequestPacket request;
                request.formId = id;
                request.data = R"({"type":"form","title":"Ready","content":"","buttons":[]})";
                modal.InjectIncoming(request.kId, net::Encode(request));
            };
            BedrockSession::ServerForm accepted;
            receive(std::numeric_limits<uint32_t>::max());
            t.Check(!modal.TakeServerForm(accepted) && replies ==
                        std::vector<std::vector<uint8_t>>{{255, 255, 255, 255, 15, 0, 1, 1}},
                    "a request before a world replies immediately with its unsigned ID and Busy");
            replies.clear();
            modal.BeginReplayMode("modal-form-busy", 7, kBedrockProtocol);
            modal.SetModalFormUiBusy(true);
            receive(8);
            t.Check(!modal.TakeServerForm(accepted) && replies == std::vector<std::vector<uint8_t>>{{8, 0, 1, 1}},
                    "a blocked UI responds Busy immediately without queuing the request");
            replies.clear();
            modal.SetModalFormUiBusy(false);
            receive(9);
            t.Check(modal.TakeServerForm(accepted) && accepted.id == 9 && replies.empty(),
                    "an eligible world presents the request and waits for a user response");
            receive(10);
            proto::ServerSettingsResponsePacket settings;
            settings.formId = 11;
            settings.data = "settings";
            modal.InjectIncoming(settings.kId, net::Encode(settings));
            modal.SetModalFormUiBusy(true);
            t.Check(!modal.TakeServerForm(accepted) && modal.HasServerSettingsForm() &&
                        replies == std::vector<std::vector<uint8_t>>{{10, 0, 1, 1}},
                    "a newly blocked UI rejects the waiting modal without consuming server settings");
        }

        {
            BedrockSession settings;
            settings.BeginReplayMode("server-settings-response", 7, kBedrockProtocol);
            int replies = 0;
            settings.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
            constexpr auto id = proto::ServerSettingsResponsePacket::kId;
            settings.InjectIncoming(id, {7, 1, 'a'});
            settings.InjectIncoming(id, {255, 255, 255, 255, 15, 1, 'b'});
            BedrockSession::ServerForm form;
            t.Check(settings.HasServerSettingsForm() && !settings.TakeServerForm(form) && replies == 0,
                    "receiving settings makes it available without opening a modal or sending a reply");
            t.Check(settings.QueueServerSettingsForm() && settings.TakeServerForm(form) &&
                        form.id == std::numeric_limits<uint32_t>::max() && form.json == "b" &&
                        !settings.TakeServerForm(form),
                    "opening settings uses the newest payload and preserves its unsigned ID");
            settings.InjectIncoming(id, {8, 0});
            t.Check(!settings.HasServerSettingsForm() && !settings.QueueServerSettingsForm(),
                    "an empty replacement removes the settings action");
            settings.InjectIncoming(id, {9, 1, 'c'});
            settings.ResetServerGui();
            t.Check(!settings.HasServerSettingsForm() && replies == 0,
                    "reconnecting drops the previous server's settings state");
        }

        {
            BedrockSession commandsSession;
            commandsSession.BeginReplayMode("soft-enum", 7, kBedrockProtocol);
            int replies = 0;
            commandsSession.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
            const auto deliver = [&]<class P>(const P& packet) {
                commandsSession.InjectIncoming(P::kId, net::Encode(packet));
            };
            const auto values = [&](size_t index) -> std::vector<std::string> {
                const auto commands = commandsSession.Commands();
                if (commands.size() != 1 || commands[0].overloads.size() != 1 ||
                    commands[0].overloads[0].size() != 2)
                    return {};
                return commands[0].overloads[0][index].values;
            };
            using Action = proto::UpdateSoftEnumPacketActionType;
            using EnumType = proto::AvailableCommandsPacketCommandDataEntryOverloadsEntryParametersEntryEnumType;
            proto::AvailableCommandsPacket initial;
            initial.enumValues = {"fixed"};
            initial.enums.emplace_back().values = {0};
            initial.dynamicEnums.push_back({"items", {"first", "second"}});
            auto& command = initial.commandData.emplace_back();
            command.name = "pick";
            command.permissionLevel = "Any";
            command.alias = -1;
            auto& parameters = command.overloads.emplace_back().parameters;
            parameters.emplace_back().enumType = EnumType::SoftEnum;
            parameters.emplace_back().enumType = EnumType::Enum;
            deliver(initial);
            const uint32_t version = commandsSession.CommandsVersion();
            deliver(proto::UpdateSoftEnumPacket{"items", {"second"}, static_cast<Action>(9)});
            deliver(proto::UpdateSoftEnumPacket{"", {"fixed"}, Action::Remove});
            deliver(proto::UpdateSoftEnumPacket{"unknown", {"third"}, Action::Add});
            t.Equal(commandsSession.CommandsVersion(), version, "unknown operations and names leave command suggestions unchanged");
            constexpr auto id = proto::UpdateSoftEnumPacket::kId;
            commandsSession.InjectIncoming(id, {5, 'i', 't', 'e', 'm', 's', 2, 6, 's', 'e', 'c', 'o', 'n', 'd',
                                        5, 't', 'h', 'i', 'r', 'd', 0});
            t.Check(values(0) == std::vector<std::string>{"first", "second", "third"} &&
                        values(1) == std::vector<std::string>{"fixed"},
                    "Add appends new values once and leaves the fixed enum alone");
            deliver(proto::UpdateSoftEnumPacket{"items", {"second"}, Action::Remove});
            t.Check(values(0) == std::vector<std::string>{"first", "third"},
                    "Remove deletes the target value and preserves order");
            deliver(proto::UpdateSoftEnumPacket{"items", {"replacement"}, Action::Update});
            t.Check(values(0) == std::vector<std::string>{"replacement"} &&
                        commandsSession.CommandsVersion() == version + 3 && replies == 0,
                    "Update replaces the registered enum without a network reply");
        }

        {
            BedrockSession settings;
            std::vector<std::pair<uint32_t, std::vector<uint8_t>>> sent;
            settings.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
                sent.emplace_back(id, bytes);
            });
            constexpr auto request = proto::ServerSettingsRequestPacket::kId;
            settings.BeginReplayMode("server-settings-request", 0, kBedrockProtocol);
            t.Check(!settings.SendServerSettingsRequest() && sent.empty(),
                    "server settings are unavailable before joining the world");
            settings.BeginReplayMode("server-settings-request", 7, kBedrockProtocol);
            settings.InjectIncoming(request, {});
            t.Check(sent.empty(), "a clientbound settings request has no effect");
            t.Check(settings.SendServerSettingsRequest() && settings.SendServerSettingsRequest() &&
                        sent == std::vector<std::pair<uint32_t, std::vector<uint8_t>>>{{request, {}}, {request, {}}},
                    "each settings entry sends one empty server settings request");
        }

        proto::GuiDataPickItemPacket pick;
        pick.itemName = "first item";
        pick.itemEffects = "first effect";
        pick.hotbarSlot = 8;
        {
            BedrockSession noPlayer;
            noPlayer.BeginReplayMode("pick-without-player", 0, kBedrockProtocol);
            noPlayer.InjectIncoming(pick.kId, net::Encode(pick));
            GuiDataState::Notice pending;
            t.Check(!noPlayer.TakePickItemNotice(pending) && noPlayer.PickItemFlash().slot == -1,
                    "pick-item cannot flash or show a popup before the local player exists");
        }
        inject(pick);
        pick.itemName = "replacement item";
        pick.itemEffects = "replacement effect";
        pick.hotbarSlot = 1;
        inject(pick);
        GuiDataState::Notice notice;
        t.Check(session.TakePickItemNotice(notice) && notice.name == pick.itemName &&
                    notice.effects == pick.itemEffects,
                "pick-item updates the latest localized popup and its effect text");
        t.Check(!session.TakePickItemNotice(notice), "pick-item popup is not queued or replayed");
        t.Equal(session.PickItemFlash().slot, 1, "pick-item records the requested flash slot");
        t.Equal(session.GetInventory().selected, 3, "pick-item leaves hotbar selection alone");
        auto bytes = net::Encode(pick);
        bytes.pop_back();
        session.InjectIncoming(pick.kId, bytes);
        t.Check(!session.TakePickItemNotice(notice), "truncated pick-item cannot partially update the UI");

        {
            BedrockSession forms;
            forms.BeginReplayMode("close-server-form", 7, kBedrockProtocol);
            const auto deliver = [&]<class P>(const P& packet) {
                forms.InjectIncoming(P::kId, net::Encode(packet));
            };
            unsigned replies = 0;
            forms.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
            proto::ModalFormRequestPacket modal;
            modal.formId = 1;
            modal.data = R"({"type":"form","title":"Old","content":"","buttons":[]})";
            deliver(modal);
            forms.InjectIncoming(proto::ClientboundCloseFormPacket::kId, {});
            BedrockSession::ServerForm active;
            t.Check(forms.TakeServerForm(active) && active.serverRevision &&
                        !forms.ServerFormClosed(*active.serverRevision),
                    "a close before a modal is on the UI stack leaves the pending request available");
            modal.formId = 2;
            deliver(modal);

            forms.NetLevel().EnsureChunk(0, 0);
            auto signData = json::Value::MakeObject();
            signData.Set("id", json::Value("Sign"));
            forms.BlockEntities().Set(1, 2, 3, signData);
            proto::OpenSignPacket sign;
            sign.position = {1, 2, 3};
            deliver(sign);

            forms.InjectIncoming(proto::ClientboundCloseFormPacket::kId, {});
            t.Check(active.serverRevision && forms.ServerFormClosed(*active.serverRevision),
                    "packet 310 invalidates the active modal without a response");
            BedrockSession::ServerForm next;
            t.Check(forms.TakeServerForm(next) && !next.serverRevision && next.json.contains("Edit Sign") &&
                        !forms.TakeServerForm(next),
                    "packet 310 removes queued modals and preserves the sign editor");
            modal.formId = 3;
            deliver(modal);
            t.Check(forms.TakeServerForm(next) && next.id == 3 && next.serverRevision &&
                        !forms.ServerFormClosed(*next.serverRevision) && replies == 0,
                    "a later modal remains open and the server close never emits a response");
            if (next.serverRevision)
                forms.FinishServerForm(*next.serverRevision);
            modal.formId = 4;
            deliver(modal);
            forms.InjectIncoming(proto::ClientboundCloseFormPacket::kId, {});
            t.Check(forms.TakeServerForm(next) && next.id == 4,
                    "a user-dismissed modal no longer lets an empty stack consume a queued request");
            forms.SetSentTap({});
        }

        proto::SetPlayerInventoryOptionsPacket options;
        options.leftTab = static_cast<decltype(options.leftTab)>(5);
        options.rightTab = static_cast<decltype(options.rightTab)>(3);
        options.filtering = true;
        options.layout = static_cast<decltype(options.layout)>(2);
        options.craftingLayout = static_cast<decltype(options.craftingLayout)>(1);
        inject(options);
        auto inventory = session.GetInventoryUiOptions();
        t.Check(inventory.serial == 1 && inventory.leftTab == 5 && inventory.rightTab == 3 &&
                    inventory.filtering && inventory.layout == 2 && inventory.craftingLayout == 1,
                "inventory options replace all five fields");
        options.leftTab = static_cast<decltype(options.leftTab)>(-7);
        options.filtering = false;
        inject(options);
        inventory = session.GetInventoryUiOptions();
        t.Check(inventory.serial == 2 && inventory.leftTab == -7 && !inventory.filtering,
                "option storage preserves enum values just as the reference copy does");
        bytes = net::Encode(options);
        bytes.pop_back();
        session.InjectIncoming(options.kId, bytes);
        t.Equal(session.GetInventoryUiOptions().serial, uint64_t{2},
                "truncated option packet leaves the previous snapshot intact");

        {
            BedrockSession health;
            health.BeginReplayMode("set-health", 0, kBedrockProtocol);
            size_t healthReplies = 0;
            health.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++healthReplies; });
            health.InjectIncoming(proto::SetHealthPacket::kId, {28});
            t.Check(health.GetVitals().health == 20 && !health.GetVitals().known,
                    "SetHealth leaves vitals unchanged without a local player");

            health.BeginReplayMode("set-health", 7, kBedrockProtocol);
            health.InjectIncoming(proto::SetHealthPacket::kId, {28});
            t.Check(health.GetVitals().health == 14 && health.GetVitals().known,
                    "SetHealth changes the local player's visible health");
            health.InjectIncoming(proto::SetHealthPacket::kId, {0});
            t.Equal(health.GetVitals().health, 0.0f, "SetHealth applies a depleted health value");
            health.InjectIncoming(proto::SetHealthPacket::kId, {40});
            t.Equal(health.GetVitals().health, 20.0f, "SetHealth restores health on respawn");
            t.Equal(healthReplies, size_t{0}, "SetHealth sends no immediate reply");
        }

        proto::SetPlayerFurnaceOptionsPacket furnace;
        for (int type = 1; type <= 3; ++type) {
            furnace.furnaceType = static_cast<decltype(furnace.furnaceType)>(type);
            furnace.furnaceOptions = {type + 10, type == 2, type + 20};
            inject(furnace);
        }
        for (int type = 1; type <= 3; ++type) {
            const auto stored = session.GetFurnaceUiOptions(type);
            t.Check(stored.serial == 1 && stored.leftTab == type + 10 &&
                        stored.filtering == (type == 2) && stored.layout == type + 20,
                    "each furnace kind has independent preferences");
        }
        for (const int type : {0, 4, 255}) {
            furnace.furnaceType = static_cast<decltype(furnace.furnaceType)>(type);
            inject(furnace);
        }
        t.Equal(session.GetFurnaceUiOptions(1).serial, uint64_t{1},
                "out-of-range furnace kinds cannot overwrite a valid kind");
        t.Equal(session.GetFurnaceUiOptions(0).serial, uint64_t{0}, "invalid lookup is empty");
        {
            using EntryType = proto::SetScorePacketEntriesEntryEntryType;
            const auto display = [&](const std::string& name) {
                proto::SetDisplayObjectivePacket objective;
                objective.displaySlot = "sidebar";
                objective.objectiveName = name;
                objective.displayName = name;
                objective.criteriaName = "dummy";
                inject(objective);
            };
            const auto setScore = [&](const std::string& objective, int64_t id) {
                proto::SetScorePacket score;
                auto& entry = score.entries.emplace_back();
                entry.entryType = EntryType::FakePlayer;
                entry.entryTypeName = "ChangeFakePlayer";
                entry.scoreboardId = id;
                entry.objectiveName2 = objective;
                entry.score = 8;
                entry.customName = "row";
                inject(score);
            };

            setScore("a", 5);
            display("a");
            t.Check(session.Scoreboard().rows.empty(), "score changes require an existing objective");
            setScore("a", 5);
            setScore("a", 6);
            display("b");
            setScore("b", 5);

            // One removal, scoreboard ID 5, with an objective present (a).
            session.InjectIncoming(proto::SetScorePacket::kId, {1, 0, 6, 'R', 'e', 'm', 'o', 'v', 'e', 10, 1, 1, 'a'});
            t.Check(session.Scoreboard().rows.size() == 1 && session.Scoreboard().rows[0].order == 5,
                    "named score removal leaves the same entry in a different objective");
            display("a");
            t.Check(session.Scoreboard().rows.size() == 1 && session.Scoreboard().rows[0].order == 6,
                    "named score removal clears only the selected entry");
            setScore("a", 5);

            // One removal, scoreboard ID 5, without an objective.
            session.InjectIncoming(proto::SetScorePacket::kId, {1, 0, 6, 'R', 'e', 'm', 'o', 'v', 'e', 10, 0});
            t.Check(session.Scoreboard().rows.size() == 1 && session.Scoreboard().rows[0].order == 6,
                    "global score removal preserves unrelated scoreboard IDs");
            display("b");
            t.Check(session.Scoreboard().rows.empty() && replies == 0,
                    "global score removal reaches other objectives with no reply");
        }

        proto::PlayerLocationPacket location;
        location.entityUniqueId = 99;
        location.type = proto::PlayerLocationPacketType::Coordinates;
        location.position = proto::Vec3F{1.0e20f, -1.0e20f, 1.0e20f};
        inject(location);
        auto locations = session.GetTrackedPlayerLocations();
        t.Check(locations.contains(99) && locations.at(99) && locations.at(99)->x == 1.0e20f,
                "location accepts any finite coordinates even for an unloaded actor");
        location.position = proto::Vec3F{2, 3, 4};
        inject(location);
        t.Check(session.GetTrackedPlayerLocations().at(99)->y == 3,
                "location update replaces the previous position");
        location.type = proto::PlayerLocationPacketType::TypeHide;
        location.position.reset();
        location.entityUniqueId = 100;
        inject(location);
        locations = session.GetTrackedPlayerLocations();
        t.Check(locations.contains(100) && !locations.at(100),
                "hide creates a hidden entry even for an unknown unique ID");
        location.entityUniqueId = 99;
        inject(location);
        t.Check(!session.GetTrackedPlayerLocations().at(99), "hide replaces an existing coordinate");
        const std::vector<uint8_t> coordinates{0x05, 0x00, 0x12, 0x00, 0x00, 0x80, 0x3f,
                                               0x00, 0x00, 0x00, 0xc0, 0xff, 0xff, 0x7f, 0x7f};
        const std::vector<uint8_t> hide{0x05, 0x01, 0x12};
        session.InjectIncoming(proto::PlayerLocationPacket::kId, coordinates);
        const auto literal = session.GetTrackedPlayerLocations().at(-3);
        t.Check(literal && literal->x == 1 && literal->y == -2 &&
                    literal->z == std::numeric_limits<float>::max(),
                "2225 locator bytes preserve the negative actor ID and all finite coordinates");
        session.InjectIncoming(proto::PlayerLocationPacket::kId, hide);
        t.Check(!session.GetTrackedPlayerLocations().at(-3),
                "2225 hide packet makes the locator entry unavailable without position bytes");

        entity::Entity actor;
        t.Check(!session.Entities().FindUnique(99, actor), "locations do not spawn or transform an actor");
        t.Equal(replies, size_t{0}, "these clientbound UI packets generate no protocol reply");
        session.SetSentTap({});
        session.ResetServerGui();
        t.Check(!session.TakePickItemNotice(notice) && session.PickItemFlash().slot == -1 &&
                    session.GetInventoryUiOptions().serial == 0 &&
                    session.GetFurnaceUiOptions(2).serial == 0,
                "reconnection reset removes previous server UI state");

        BedrockSession beforePlayer;
        beforePlayer.InjectIncoming(proto::PlayerLocationPacket::kId, coordinates);
        beforePlayer.InjectIncoming(proto::PlayerLocationPacket::kId, hide);
        t.Check(beforePlayer.GetTrackedPlayerLocations().empty(),
                "locator updates wait until the local world is initialized");
        beforePlayer.InjectIncoming(options.kId, net::Encode(options));
        furnace.furnaceType = proto::SetPlayerFurnaceOptionsPacketFurnaceType::Furnace;
        beforePlayer.InjectIncoming(furnace.kId, net::Encode(furnace));
        t.Equal(beforePlayer.GetInventoryUiOptions().serial, uint64_t{0},
                "inventory preferences are ignored before a local player exists");
        t.Equal(beforePlayer.GetFurnaceUiOptions(1).serial, uint64_t{0},
                "valid furnace preferences are ignored before a local player exists");
        for (float value : {std::numeric_limits<float>::infinity(),
                            std::numeric_limits<float>::quiet_NaN()}) {
            BedrockSession invalid;
            invalid.BeginReplayMode("invalid-location", 7, kBedrockProtocol);
            location.type = proto::PlayerLocationPacketType::Coordinates;
            location.position = proto::Vec3F{0, value, 0};
            invalid.InjectIncoming(location.kId, net::Encode(location));
            t.Check(invalid.GetDisconnectInfo().happened && invalid.GetDisconnectInfo().reason == 90 &&
                        invalid.GetTrackedPlayerLocations().empty(),
                    "invalid location triggers BadPacket without contaminating locator state");
        }
        for (int protocol : {944, 2193, kBedrockProtocol}) {
            const net::context::ScopedSettings context({protocol, -1});
            BedrockSession containers;
            containers.BeginReplayMode("container-lifecycle", 7, protocol);
            std::vector<proto::PacketViolationWarningPacket> warnings;
            std::vector<proto::ContainerClosePacket> closes;
            std::vector<std::vector<uint8_t>> warningBytes;
            bool decoded = true;
            containers.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
                net::ReadStream stream(body.data(), body.size());
                if (id == proto::PacketViolationWarningPacket::kId) {
                    proto::PacketViolationWarningPacket warning;
                    decoded &= proto::Read(stream, warning) && stream.remaining() == 0;
                    warnings.push_back(std::move(warning));
                    warningBytes.push_back(body);
                } else if (id == proto::ContainerClosePacket::kId) {
                    proto::ContainerClosePacket close;
                    decoded &= proto::Read(stream, close) && stream.remaining() == 0;
                    closes.push_back(close);
                }
            });
            const auto deliver = [&]<class P>(const P& packet) {
                containers.InjectIncoming(P::kId, net::Encode(packet));
            };
            proto::ContainerOpenPacket open;
            open.windowId = static_cast<proto::WindowID>(4);
            open.runtimeEntityId = -1;
            open.coordinates = {0, 64, 0};
            constexpr int32_t chestRuntime = 0x39c828f1;
            auto& palette = BlockPalette::Instance();
            palette.LearnName(chestRuntime, "minecraft:chest");
            containers.NetLevel().EnsureChunk(0, 0);
            containers.NetLevel().SetBlock(0, 64, 0, palette.Intern(chestRuntime));
            proto::AddEntityPacket horse;
            horse.runtimeId = 8;
            horse.uniqueId = 18;
            horse.entityType = "minecraft:horse";
            deliver(horse);
            proto::ContainerClosePacket close;
            close.windowId = static_cast<proto::WindowID>(99);
            close.windowType = proto::WindowType::None;
            close.server = false;
            deliver(close);
            close.server = true;
            deliver(close);
            t.Check(warnings.empty() && closes.empty() && !containers.TakeServerClosedInventory(),
                    "container close without an active manager neither warns nor acknowledges");

            for (auto type : {proto::WindowType::Container, proto::WindowType::Workbench,
                              proto::WindowType::Furnace, proto::WindowType::Horse,
                              proto::WindowType::Inventory}) {
                warnings.clear();
                warningBytes.clear();
                closes.clear();
                open.windowType = type;
                open.runtimeEntityId = type == proto::WindowType::Horse ? horse.uniqueId : -1;
                deliver(open);
                t.Check(containers.InventoryIsOpen(), "container open establishes the current manager");
                close.server = false;
                close.windowType = proto::WindowType::None;
                deliver(close);
                t.Check(containers.InventoryIsOpen() && !containers.TakeServerClosedInventory() &&
                            warnings.size() == 1 && closes.empty(),
                        "unsolicited close response preserves the manager and sends only a warning");
                if (!warnings.empty()) {
                    const auto& warning = warnings.back();
                    t.Check(static_cast<int32_t>(warning.violationType) == -1 &&
                                static_cast<int32_t>(warning.severity) == 0 && warning.packetId == 156 &&
                                warning.reason == "Server sent a ContainerClosePacket response packet when it should have sent the server initiated packet",
                            "container warning uses the recovered type, severity, cause and exact context");
                    const auto& raw = warningBytes.back();
                    t.Check(raw.size() > 5 && raw[0] == 1 && raw[1] == 0 &&
                                raw[2] == 0xb8 && raw[3] == 2,
                            "warning serializes literal signed -1, zero and packet cause 156");
                }
                close.server = true;
                close.windowType = type == proto::WindowType::Container
                                       ? proto::WindowType::Workbench : proto::WindowType::Container;
                deliver(close);
                t.Check(containers.InventoryIsOpen() && !containers.TakeServerClosedInventory() &&
                            closes.empty(),
                        "server close waits for a matching screen type and sends no early response");
                close.windowType = type;
                deliver(close);
                t.Check(containers.InventoryIsOpen() && containers.TakeServerClosedInventory() &&
                            !containers.TakeServerClosedInventory() && closes.empty(),
                        "matching server close is consumed once by the screen without an early response");
                containers.CloseInventory();
                t.Check(!containers.InventoryIsOpen() && !containers.ChestOpen() &&
                            !containers.HorseOpen() && !containers.WorkbenchOpen() && closes.size() == 1,
                        "screen closure removes the manager and sends one close");
                if (!closes.empty()) {
                    t.Check(closes[0].windowId == open.windowId &&
                                closes[0].windowType == proto::WindowType::None && !closes[0].server,
                            "close uses the current manager ID, type None and response flag");
                }
                close.server = false;
                deliver(close);
                containers.CloseInventory();
                t.Check(warnings.size() == 1 && closes.size() == 1 && !containers.InventoryIsOpen(),
                        "later response and repeated UI close do not send a second close or warning");
            }

            warnings.clear();
            closes.clear();
            open.windowType = proto::WindowType::Workbench;
            deliver(open);
            containers.CloseInventory();
            t.Check(closes.size() == 1 && closes[0].windowId == open.windowId &&
                        closes[0].windowType == proto::WindowType::None,
                    "ordinary player-initiated close uses the same manager deletion packet");
            open.windowId = static_cast<proto::WindowID>(5);
            deliver(open);
            close.server = false;
            deliver(close);
            t.Check(warnings.size() == 1 && containers.InventoryIsOpen(),
                    "a late response while a new manager exists warns without comparing window IDs");
            close.server = true;
            close.windowType = open.windowType;
            deliver(close);
            auto truncated = net::Encode(close);
            truncated.pop_back();
            containers.InjectIncoming(close.kId, truncated);
            t.Check(containers.TakeServerClosedInventory(),
                    "a truncated close cannot overwrite a pending valid close");
            deliver(close);
            containers.BeginReplayMode("new-container-session", 7, protocol);
            t.Check(!containers.InventoryIsOpen() && !containers.TakeServerClosedInventory() &&
                        !containers.TakeWorkbenchOpened() && !containers.ChestOpen(),
                    "session reset clears container lifecycle and pending UI-open/close signals");
            t.Check(decoded, "all container responses decode completely in the negotiated profile");
            containers.SetSentTap({});

            BedrockSession absent;
            size_t absentReplies = 0;
            absent.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++absentReplies; });
            absent.InjectIncoming(open.kId, net::Encode(open));
            absent.InjectIncoming(close.kId, net::Encode(close));
            t.Check(!absent.InventoryIsOpen() && absentReplies == 0,
                    "container packets before a local player exists do not establish state or reply");
            absent.SetSentTap({});
        }

        {
            BedrockSession containers;
            containers.BeginReplayMode("container-targets", 7, kBedrockProtocol);
            unsigned replies = 0;
            containers.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
            const auto deliver = [&]<class P>(const P& packet) {
                containers.InjectIncoming(P::kId, net::Encode(packet));
            };
            proto::ContainerOpenPacket open;
            open.windowId = static_cast<proto::WindowID>(4);
            open.windowType = proto::WindowType::Container;
            open.runtimeEntityId = -1;
            open.coordinates = {0, 64, 0};
            deliver(open);
            t.Check(!containers.InventoryIsOpen(), "a block container open requires an available container block");
            containers.NetLevel().EnsureChunk(0, 0);
            deliver(open);
            t.Check(!containers.InventoryIsOpen(), "air in a resident chunk cannot open a block container");
            proto::AddEntityPacket mount;
            mount.runtimeId = 81;
            mount.uniqueId = -84;
            mount.entityType = "minecraft:horse";
            deliver(mount);
            open.windowType = proto::WindowType::Horse;
            open.runtimeEntityId = static_cast<int64_t>(mount.runtimeId);
            deliver(open);
            t.Check(!containers.InventoryIsOpen(), "a runtime ID does not identify the owner of an actor container");
            open.runtimeEntityId = mount.uniqueId;
            deliver(open);
            t.Check(containers.HorseOpen() && containers.GetInventory().horseEntity == 81 && replies == 0,
                    "the unique actor establishes the screen and its runtime identity drives the preview");
            containers.SetSentTap({});
        }
        {
            BedrockSession closeSession;
            closeSession.BeginReplayMode("container-close-wire", 7, kBedrockProtocol);
            std::vector<std::vector<uint8_t>> replies;
            closeSession.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
                if (id == proto::ContainerClosePacket::kId)
                    replies.push_back(body);
            });
            proto::ContainerOpenPacket open;
            open.windowId = static_cast<proto::WindowID>(41);
            open.windowType = proto::WindowType::Workbench;
            open.runtimeEntityId = -1;
            closeSession.InjectIncoming(open.kId, net::Encode(open));
            const std::vector<uint8_t> serverClose = {99, 1, 1};
            closeSession.InjectIncoming(proto::ContainerClosePacket::kId, serverClose);
            closeSession.InjectIncoming(proto::ContainerClosePacket::kId, serverClose);
            t.Check(replies.empty() && closeSession.TakeServerClosedInventory() &&
                        !closeSession.TakeServerClosedInventory(),
                    "two server close instructions schedule one screen close before any response");
            closeSession.CloseInventory();
            closeSession.CloseInventory();
            t.Check(replies == std::vector<std::vector<uint8_t>>{{41, 0xf7, 0}},
                    "screen teardown writes the manager ID, signed None type and client flag exactly once");

            open.windowId = static_cast<proto::WindowID>(42);
            closeSession.InjectIncoming(open.kId, net::Encode(open));
            closeSession.InjectIncoming(proto::ContainerClosePacket::kId, serverClose);
            open.windowId = static_cast<proto::WindowID>(43);
            closeSession.InjectIncoming(open.kId, net::Encode(open));
            t.Check(closeSession.InventoryIsOpen() && !closeSession.TakeServerClosedInventory() &&
                        replies.size() == 1,
                    "a replacement manager does not consume the old screen's pending close");
            closeSession.SetSentTap({});
        }
        {
            const auto previousProtocol = net::context::Protocol();
            BedrockSession camera;
            camera.BeginReplayMode("camera-2193", 7, 2193);
            size_t cameraReplies = 0;
            camera.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++cameraReplies; });
            // Fade in immediately, hold for ten seconds, then fade out immediately.
            // No sleep or time-sensitive interpolation sample is needed.
            camera.InjectIncoming(proto::CameraInstructionPacket::kId,
                                  {0, 0, 1, 1,
                                   0, 0, 0, 0, 0, 0, 0x20, 0x41, 0, 0, 0, 0,
                                   1, 0, 0, 0x80, 0x3e, 0, 0, 0, 0x3f, 0, 0, 0x40, 0x3f,
                                   0, 0, 0, 0, 0, 0});
            camera.Camera().Tick({}, {});
            const auto tint = camera.Camera().Tint();
            t.Check(tint.r == 0.25f && tint.g == 0.5f && tint.b == 0.75f && tint.a == 1.0f,
                    "literal 2193 fade timing and color reach the live camera consumer");

            camera.InjectIncoming(proto::CameraInstructionPacket::kId,
                                  {0, 0, 0, 0, 0, 1, 0, 0, 0xb4, 0x42, 0, 0, 0, 0,
                                   7, 'I', 'N', '_', 'Q', 'U', 'A', 'D', 0, 0, 0, 0});
            t.Equal(camera.Camera().Fov(70.0f), 90.0f,
                    "literal 2193 FOV with a registered uppercase name reaches camera state");
            t.Equal(cameraReplies, size_t{0}, "camera instructions do not invent a protocol reply");
            camera.SetSentTap({});
            net::context::SetProtocol(previousProtocol);
        }
        {
            BedrockSession scoreboard;
            scoreboard.BeginReplayMode("remove-objective", 7, kBedrockProtocol);
            int replies = 0;
            scoreboard.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
            const auto display = [&](const std::string& name) {
                proto::SetDisplayObjectivePacket objective;
                objective.displaySlot = "sidebar";
                objective.objectiveName = name;
                objective.displayName = name;
                objective.criteriaName = "dummy";
                scoreboard.InjectIncoming(objective.kId, net::Encode(objective));
            };
            const auto populate = [&](const std::string& objective, int64_t id) {
                proto::SetScorePacket packet;
                auto& entry = packet.entries.emplace_back();
                entry.entryType = proto::SetScorePacketEntriesEntryEntryType::FakePlayer;
                entry.entryTypeName = "ChangeFakePlayer";
                entry.scoreboardId = id;
                entry.objectiveName2 = objective;
                entry.score = 4;
                entry.customName = "entry";
                scoreboard.InjectIncoming(packet.kId, net::Encode(packet));
            };
            display("b");
            populate("b", 8);
            display("a");
            populate("a", 7);
            constexpr auto remove = proto::RemoveObjectivePacket::kId;
            scoreboard.InjectIncoming(remove, {1, 'x'});
            scoreboard.InjectIncoming(remove, {1});
            t.Check(scoreboard.Scoreboard().visible && scoreboard.Scoreboard().rows.size() == 1,
                    "missing or incomplete objective removal leaves the sidebar intact");
            scoreboard.InjectIncoming(remove, {1, 'a'});
            t.Check(!scoreboard.Scoreboard().visible, "removing the active objective clears the sidebar");
            display("b");
            const auto unrelated = scoreboard.Scoreboard();
            t.Check(unrelated.rows.size() == 1 && unrelated.rows[0].order == 8,
                    "objective removal preserves other objectives and their scores");
            display("a");
            t.Check(scoreboard.Scoreboard().visible && scoreboard.Scoreboard().rows.empty() && replies == 0,
                    "recreating a removed objective starts empty and sends no acknowledgement");
        }

        {
            BedrockSession retail;
            retail.BeginReplayMode("retail-game-test-request", 7, kBedrockProtocol);
            std::vector<uint32_t> sent;
            retail.SetSentTap([&](uint32_t id, const std::vector<uint8_t>&) { sent.push_back(id); });
            retail.InjectIncoming(proto::GameTestRequestPacket::kId,
                                  {0x0e, 0x06, 0x02, 0x01, 0x03, 0x7f, 0x0c, 0x08, 1, 'x'});
            BedrockSession::ServerForm form;
            t.Check(sent.empty() && retail.TakeChat().empty() && !retail.TakeServerForm(form),
                    "an incoming internal game test request has no effect in a retail session");
            t.Check(retail.SendCommand("/gametest run test:basic") &&
                        sent == std::vector<uint32_t>{proto::CommandRequestPacket::kId},
                    "a player command uses CommandRequest instead of the internal game test packet");
            retail.SetSentTap({});
        }

        {
            BedrockSession session;
            std::vector<std::vector<uint8_t>> settings;
            size_t ordinaryCommands = 0;
            session.SetSentTap([&](uint32_t id, const auto& body) {
                if (id == proto::SettingsCommandPacket::kId)
                    settings.push_back(body);
                else if (id == proto::CommandRequestPacket::kId)
                    ++ordinaryCommands;
            });
            t.Check(!session.SendGameRuleSetting("locatorbar", 1, true) && settings.empty(),
                    "world settings require a live local player");
            session.BeginReplayMode("world-settings", 7, kBedrockProtocol);
            t.Check(session.SendGameRuleSetting("locatorbar", 1, true) &&
                        session.SendGameRuleSetting("randomtickspeed", 3, false) &&
                        session.SendSettingsCommand("/daylock false"),
                    "world rules and daylock send through the settings packet");
            constexpr std::array<std::string_view, 3> commands{
                "/gamerule playerWaypoints true", "/gamerule randomtickspeed 3", "/daylock false"};
            bool exact = settings.size() == commands.size() && ordinaryCommands == 0;
            for (size_t i = 0; exact && i < commands.size(); ++i) {
                const auto& bytes = settings[i];
                exact = bytes.size() == commands[i].size() + 2 && bytes.front() == commands[i].size() &&
                        bytes.back() == 0 &&
                        std::equal(commands[i].begin(), commands[i].end(), bytes.begin() + 1);
            }
            t.Check(exact, "settings commands preserve the exact slash command and output flag");
            if (!settings.empty())
                session.InjectIncoming(proto::SettingsCommandPacket::kId, settings.front());
            t.Check(settings.size() == commands.size() && ordinaryCommands == 0,
                    "the client does not execute or reply to a received settings command packet");
        }

        return t.Finish();
    }
}

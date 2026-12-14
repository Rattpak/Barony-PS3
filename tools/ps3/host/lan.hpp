// Included inside HostScenario after the shared menu and recording helpers.
bool isLan() { return phase == "lan-host" || phase == "lan-client"; }

void runLan() {
    enum class Action { Choose, Address, Connect, Login, Pair, Ready, Start, Sync, Floor,
                        Move, Disconnect, Recover, Finish };
    static Action action = Action::Choose;
    static Uint32 startTick = 0;
    static double initialX = 0, initialY = 0;
    const bool host = phase == "lan-host";
    const int local = host ? 0 : 1;
    const int remote = host ? 1 : 0;
    const auto elapsed = Clock::now() - changed;
    auto menu = MainMenu::main_menu_frame;
    const auto next = [&](Action state, const char* event = nullptr) {
        if (event) log(event);
        action = state;
        startTick = ticks;
        advance(Step::Lan);
    };
    const auto active = [&] {
        return !intro && !loading && !fadealpha && !gamePaused && players[local] &&
            players[local]->entity && stats[local] && stats[local]->HP > 0;
    };
    const auto paired = [&] {
        return directConnect && clientnum == local && multiplayer == (host ? SERVER : CLIENT) &&
            !client_disconnected[0] && !client_disconnected[1] && !splitscreen &&
            players[remote] && players[remote]->entity && SplitTest::owns(local, port);
    };
    switch (action) {
    case Action::Choose:
        if (press("local_or_network_window", host ? "host_lan" : "join", Step::Lan))
            next(host ? Action::Login : Action::Address);
        break;
    case Action::Address:
        if (press("lobby_browser_window", "enter_code", Step::Lan)) next(Action::Connect);
        break;
    case Action::Connect: {
        auto* prompt = menu ? menu->findFrame("text_field_prompt") : nullptr;
        auto* field = prompt ? prompt->findField("field") : nullptr;
        if (!field) break;
#ifdef BARONY_PS3_DEBUG_PROFILE
        constexpr auto expected = "10.1.1.1:57165";
#else
        constexpr auto expected = "10.1.1.2:57165";
#endif
        if (!directConnect || std::strcmp(field->getText(), expected)) return fail("lan_address");
        if (press("text_field_prompt", "okay", Step::Lan)) next(Action::Login, "lan_connect");
        break;
    }
    case Action::Login:
        if (!menu || !menu->findFrame("lobby") || !menu->findFrame(host ? "card0" : "card1")) {
            if (!host && elapsed > std::chrono::seconds(20)) return fail("lan_join_timeout");
            break;
        }
        if (!directConnect || !net_sock || !net_packet || clientnum != local ||
                multiplayer != (host ? SERVER : CLIENT)) return fail("lan_wrong_role");
        if (host) log("lan_listen");
        next(Action::Pair, "lan_lobby");
        key(SDLK_SPACE);
        break;
    case Action::Pair:
        if (!MainMenu::isPlayerSignedIn(local) || !SplitTest::owns(local, port) ||
                !stats[local] || !stats[local]->name[0] || client_disconnected[remote]) break;
        for (int i = 2; i < MAXPLAYERS; ++i) if (!client_disconnected[i]) return fail("lan_extra_slot");
        if (host) gameModeManager.currentSession.seededRun.setup(std::to_string(seed));
        next(Action::Ready, "lan_peer");
        break;
    case Action::Ready:
        if (press(host ? "card0" : "card1", "ready", Step::Lan)) next(Action::Start, "lan_ready");
        break;
    case Action::Start:
        if (!active() || !paired()) break;
        if (currentlevel != 0 || uniqueGameKey != seed) return fail("lan_start_seed");
        floorHash = hashTiles();
        next(Action::Sync, "lan_start");
        break;
    case Action::Sync:
        // Wait for ordinary gameplay traffic on the server before invoking
        // the same debug floor transition as the single-player reference.
        if (!active() || !paired()) break;
        if (host) {
            // A Windows host can finish loading several seconds before the
            // PS3. Leave time for the remote fade and entrance assertion
            // before triggering the scripted transition.
            if (ticks - startTick < TICKS_PER_SECOND * 10 ||
                    ticks - client_keepalive[remote] >= ticks - startTick) break;
            loadnextlevel = true;
        }
        next(Action::Floor);
        break;
    case Action::Floor:
        if (!active() || !paired() || currentlevel != 1) break;
        if (secretlevel || !mapseed || uniqueGameKey != seed || !map.tiles || !map.width || !map.height)
            return fail("lan_floor_seed");
        floorHash = hashTiles();
        initialX = players[local]->entity->x;
        initialY = players[local]->entity->y;
        next(Action::Move, "lan_floor");
        key(SDLK_w);
        break;
    case Action::Move:
        if (client_disconnected[remote]) return fail("lan_disconnect_before_movement");
        if (!active() || !paired()) break;
        if (initialX == players[local]->entity->x && initialY == players[local]->entity->y) {
            if (elapsed > std::chrono::seconds(4)) return fail("lan_no_movement");
            break;
        }
        next(Action::Disconnect, "lan_moved");
        break;
    case Action::Disconnect:
        if (host) {
            if (!client_disconnected[remote]) break;
            next(Action::Recover, "lan_disconnect");
        } else {
            if (!active() || !paired() || ticks - startTick < TICKS_PER_SECOND * 4) break;
            // Same reliable disconnect packet as disconnectFromLobby. Keep
            // processing normal frames afterwards so the ACK can arrive.
            std::memcpy(net_packet->data, "DISC", 4);
            net_packet->data[4] = Uint8(local);
            net_packet->address = net_server;
            net_packet->len = 5;
            if (sendPacketSafe(net_sock, -1, net_packet, 0) <= 0) return fail("lan_disconnect_send");
            next(Action::Finish, "lan_disconnect");
        }
        break;
    case Action::Recover:
        if (ticks - startTick < TICKS_PER_SECOND) break;
        if (!active() || multiplayer != SERVER || !client_disconnected[remote] ||
                currentlevel != 1 || !SplitTest::owns(local, port)) return fail("lan_lost_host");
        next(Action::Finish, "lan_recovered");
        break;
    case Action::Finish:
        if (elapsed >= std::chrono::seconds(1)) advance(Step::Quit);
        break;
    }
}

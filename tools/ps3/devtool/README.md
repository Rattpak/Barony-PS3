# Barony PS3 developer console

For live stats, screenshots and commands, [build with the developer console enabled](../../../docs/BUILD.md#optional-developer-console). The default build leaves it off. The Network tab works with Direct Connect on either build. Choose [Direct IPv4](#join-a-ps3-or-pc-host-by-ipv4) or [ZeroTier](#join-a-friends-pc-game-over-zerotier).

Double-click **Barony Dev Tool.cmd** on Windows. Leave its console open
while you play. It launches a dashboard in your browser and waits for
the matching PS3 build. You can also run this command from the repository
root with Python 3.10 or newer.

```powershell
python -B tools/ps3/devtool/dashboard.py --open
```

The dashboard serves [127.0.0.1:57170](http://127.0.0.1:57170/) on this PC. Omit `--open` to open the URL yourself. Stop it with Ctrl+C. Scripts and styles are local. No Python packages or game assets are required on the PC.

## Offline demo and checks

```powershell
python -B tools/ps3/devtool/dashboard.py --demo --open
python -B -m unittest discover -s tools/ps3/devtool -v
```

The demo displays a **Simulation** badge and generates telemetry in memory. Commands produce simulated replies without changing gameplay. The game relay is disabled. The demo and live server share one HTTP port, so stop one before starting the other. The tests use in-memory messages and ephemeral loopback sockets.

## Join a PS3 or PC host by IPv4

Your PS3 can stay offline at `10.1.1.2`. Leave its dedicated Ethernet adapter on your Windows PC at `10.1.1.1`. The PC reaches the host over a second network connection. Use matching Barony v5.0.2 games. A PS3 host needs a port build that supports the console's own LAN address.

1. On a PS3 running 1.12.2 or later, your friend can set **Settings → Online → LAN → Port** (default UDP **57165**) and optionally enable **Request UPnP**. Confirm the settings, select **Host LAN Party** and stay in the lobby. On a compatible PC, use the LAN host option.
2. For internet play, the host's router must map a UDP port to that device's LAN IPv4 and game port. If no automatic mapping is active, the router owner can forward one UDP port manually. For example, external UDP `58000` can map to `192.168.1.42:57165` on the host's network. Use the actual device address. The host shares the router's public IPv4 and external UDP port with you privately. On the same LAN, use the device's local IPv4 and game port directly.
3. In **Network** choose **Direct IPv4**. Enter the address and UDP port from step 2, or paste both as `IP:port` into **Host IPv4**. Select **Start relay**. Wait for **Waiting for PS3**.
4. On your console choose **Direct Connect** and join **10.1.1.1:57165**. This address stays fixed even when the external port is different. The host can start when you appear in the lobby.
5. Leave the PC tool running while playing. After you leave the game, select **Stop relay**. Have the host remove any temporary manual forwarding rule.

Only forward the game port. Keep the development interface and dashboard private. The joiner's PC needs no inbound port forwarding. If the host's ISP uses carrier-grade NAT, a router rule alone may be insufficient. The ZeroTier PC-host option below can avoid that requirement.

### PS3 hosting and joining

The lobby displays the console's local address and port. **L2** toggles privacy for both the local address and the WAN address. Use the local address on the same home network. For an internet game, share the **WAN** address and port with the joining player. The game uses the LAN protocol, with no password or online matchmaking. Only share with trusted friends.

**Request UPnP** starts off each time the game boots. When enabled it requests a temporary UDP mapping on the host's router, renews it during the game and requests removal at the end. **UPnP active** means the router confirmed the mapping. Some routers omit their WAN address. **UPnP unavailable** means automatic setup failed. Use a manual UDP rule or a PC host on ZeroTier. **UPnP port in use** means another mapping exists. Choose a different host port. **Upstream NAT** means the router reports a non-public address and the first mapping may be insufficient. No router request runs on the dedicated PS3 at `10.1.1.2`.

A PS3 with an internet route can join directly. In **Lobby Browser**, press **Square** to enter the host's numeric IPv4 address and port. Press **Up** to select an existing address, **Cross** to edit, **L1** to clear and **Start** to accept. Select **Connect**. Your offline PS3 uses the same screen with the PC relay address in step 4.

## Join a friend's PC game over ZeroTier

Use **Network** on the Windows PC connected to your PS3. Your friend runs Barony on their PC. The relay PC only needs the dev tool and ZeroTier. No PS3 update is needed for a build with Direct Connect.

1. Put both PCs on the same private ZeroTier network and IPv4 subnet. Ask for your friend's **ZeroTier IPv4 address**.
2. Have your friend open **Host LAN Game** in Barony v5.0.2 on UDP port **57165** and stay in the lobby.
3. On your PC open **Network**, select **ZeroTier**, enter the host's ZeroTier IPv4, leave the UDP port at `57165` and select **Start relay**. Wait for **Waiting for PS3**.
4. On PS3 use **Direct Connect** to join **10.1.1.1:57165**. Once your character appears in the lobby, the host can start the game.
5. Keep the PC tool running while playing. You can use **Console** or close the browser tab. After leaving the game, choose **Stop relay**. Stopping the relay during co-op disconnects the PS3 from the host.

## Relay status and limits

**Waiting for PS3** means no recent game traffic from the console. Check the join address and port. **Waiting for host** after joining means the PS3 sent a request and the tool has yet to receive a Barony reply. Check the friend's address, UDP mapping, version and LAN lobby, then retry Direct Connect. The tool never resends a join automatically. **Two-way traffic** reports recent packets in both directions. The lobby itself confirms whether Barony accepted the player.

The relay starts off. On Start it checks the Windows routes, binds the PS3 side to `10.1.1.1:57165` and uses the selected outgoing adapter for one host. Allowed remote UDP ports are 1024–65535, excluding 57168, 57169, 57170 and 57172. A local Barony LAN host can occupy the same port. Stop that host before using the relay. Telemetry, console commands and screenshots stay on the dedicated link. The tool changes no routes, adapters or firewall rules. It keeps the address and counters in memory until the tool exits.

## Live connection

Run a Barony PS3 build containing the developer bridge. The PC must own `10.1.1.1` on the dedicated link. It binds UDP port 57169 and exchanges packets only with `10.1.1.2:57168`. While running, the tool sends one `HELLO 1` every second. The server retries a missing adapter every three seconds without changing network settings.

The page shows **Connected** after receiving frame statistics. After three seconds without a sample it displays **Offline**, retains the last reported values and disables command submission. A new console session clears the performance chart. The event log spans sessions while the server runs.

Use the dedicated private link. The developer protocol uses UDP with fixed endpoints and a session identifier. It provides no transport encryption or authentication. The HTTP server binds only to IPv4 loopback. Submissions require the local origin, matching host and a per-process request token. Game commands and screenshots also require the active game session.

## Reading the dashboard

- **Frame rate** charts the reported FPS over 15, 30 or 60 seconds. Average frame time and slowest frame are for the latest console sample interval, normally half a second. Range shows minimum and maximum sampled FPS over the selected chart.
- **Hardware** shows used and total XDR user memory and RSX local memory in MiB. Hover a bar for free space. Textures include render targets. Draws, triangles, uploads and waits are counter differences divided by elapsed frames. A dash means no usable interval yet.
- **SPU jobs** counts results collected by the game since startup. Older builds report only this count.
- **SPU worker** shows the percentage of the last console sample spent processing Barony jobs. **View** covers visibility checks, **Roof** covers ceiling occlusion and **Voxel** covers voxel rendering tasks on the worker. Builds that only measure visibility and roofs show zero for Voxel. Hover over the bar for time per frame and the number of timed jobs. The timer runs on the worker from wake-up through the last output request, including input transfers. It excludes sleep, final transfer completion and work outside Barony.
- **PPU wait** is the average time per frame the main processor spent waiting for an SPU result. **Peak** is the longest timed job in the sample. **Missed** counts results the game stopped waiting for, including jobs discarded without waiting. A late job contributes its time once it completes. The panel hides timing if the game has no worker clock, the connection drops or the sample is invalid.
- **Live log** keeps up to 500 matching events in a fixed scrolling window. It follows new entries until you scroll up. Your place stays fixed even as old messages roll off the list. Scroll to the bottom, press End with the log focused, or click the new-entry count to follow again. Pause holds the displayed entries until you resume. Recording continues in both modes.
- **Save Log** beside the filters downloads `barony-ps3.log` with up to 5,000 recent events as UTF-8 text, including filtered and paused events. Save before closing the PC server to keep the history. Review logs for private details before sharing. Telemetry drops are the console's own cumulative counter.

## Memory pools

Open [Memory](http://127.0.0.1:57170/#memory) with Barony PS3 1.10 or later. Older builds still show system and video totals. The game copies counters into the usual stats packet about twice per second while connected. It skips the breakdown during asynchronous loads. Short spikes can fall between samples.

**Current** is the last sample. **Peak** is the highest observed value in this session since the PC tool connected. **Floor Δ** shows the change since the first gameplay sample of this floor. Hover a size for exact bytes or a pool name for its settings key.

**Usage** shows the current size as a percentage of **Warn at**. The bar turns yellow at 75%, orange at 90% and red at 100%. Values below 75% are green. The number can exceed 100% even when the bar is full. A gray bar shows the share of total XDR or RSX for a pool with warnings turned off.

Select any column header to sort. Select it again to reverse the order. The browser remembers your choice. **Usage** starts with the highest percentages first. Missing values and pools without warning levels sort last in that column. Use **Current** to find the largest allocations across all pools.

The XDR and RSX totals show the percentage used and the amount free. Both bars turn yellow at 75% used. XDR turns orange at 12 MiB free and red at 5 MiB free. RSX turns orange at 90% used and red at 97%. These colors leave the existing log and alert settings unchanged.

The Entity and Stat rows count live object bodies. Their nested allocations are separate. UI metadata is an estimate. Other XDR includes executable code, stacks, unused heap space and allocations outside these counters. RSX rows cover texture payloads only. The total above the table also includes non-texture allocations. The tool never walks the heap or traces individual allocations.

**High** marks a reading at or above the threshold. Three consecutive readings in play or pause trigger a warning in the table, tab and log. To prevent repeated warnings the reading must fall below 90% of the threshold before it can trigger again. A warning changes no game settings and evicts nothing.

To tune warnings, edit or create `pool_limits.json` beside `dashboard.py` and restart the PC tool. Set thresholds in MiB, including fractional values. Use `null` to turn off a warning. Missing keys keep their defaults. A malformed file falls back to all defaults and logs a warning.

```json
{
  "entities": 10,
  "text": 5.5,
  "rtext": null
}
```

Filter **Save Log** for `Pools` to compare the byte counts at floor entry and when XDR reaches a new low or warning threshold. Filter for `Pool ·` to find individual warnings.

## Memory history

Filter the live log or **Save Log** export for `XDR`. The PC records free XDR, RSX usage, level and frame on the first gameplay sample of each floor. It also logs a new low when three consecutive gameplay samples have at least 8 MiB less free XDR than the lowest recorded reading. Paused samples count. The PC uses the existing telemetry stream without requesting extra work from the console.

The first sample at or below **12 MiB free** produces a warning. At **5 MiB free** or less the warning is critical. Each alert appears once per console session while the tool runs. If one sample crosses both thresholds, only the critical alert appears. Warnings also appear under the errors filter. The thresholds are estimates. LV2 counts pages reserved by the game as used, including reusable space inside its heap and any reserved save workspace. A low reading indicates limited room for new system allocations. It cannot establish a leak or predict whether a save will succeed.

## Hitches

The bridge logs each gameplay sample whose slowest frame exceeds 100 ms. The chart marks it in amber. After three seconds without telemetry, reconnecting to the same session logs a possible hitch or link interruption in red. A new session resets the chart and count. When both conditions occur together the tool records a single incident with both timings. **Frame** shows the maximum frame time in the sample. **Gap** measures the interval between received samples. The frame number marks the sample end.

The panel retains the latest 128 incidents. Use **Filter log** for details including level, state and cumulative telemetry drops. **Save Log** includes hitch entries. A single sample can cover more than one slow frame. Loading, a debug capture or network trouble can all cause a gap.

## Screenshots

On PS3 build 1.03 or later, select **Screenshot** at the menu, in play or while paused. The browser downloads a timestamped PNG of the next rendered frame. Wait for a visible scene since a fade can produce a black frame. The button is disabled during loading, in simulation and with older builds.

The renderer performs one synchronized readback, which can lengthen that frame. The background worker sends the pixels over the dedicated link to PC UDP 57172, in groups of 16 chunks with selective retries. PNG encoding runs on the PC. One full HD screenshot took about 4.4 seconds to arrive in the physical test. Capture needs no Target Manager connection.

## Game commands

Press `/` to focus the input. Pick a command from its autocomplete list or type it directly. Use the arrow keys for recent commands. Submit with Enter or **Send**.

In a normal solo run on PS3 build 1.03 or later, choose **Enable cheats** or enter `/cheats 1`. **This disables achievements and score uploads for the rest of that run, including after saving and reloading.** Choose **Disable cheats** or enter `/cheats 0` to turn off the flag, god mode, Buddha mode and noclip. Changing this flag is unavailable in multiplayer, split screen, challenges, menus, cutscenes, transitions and while paused.

| Availability | Commands |
| --- | --- |
| Menu or game | `/status` |
| Menu, paused or playing on 1.04 or later | `/xmb` returns to XMB after confirmation. Save your progress first. |
| Menu or game | `/showfps`, `/showgametimer`, `/nolightflicker`, `/hidestatusicons`, `/colorblind`, `/muteping` |
| Menu or game, one decimal argument | `/fps 30` through `/fps 60`, `/fov 40` through `/fov 100`, `/crosshair 0` through `/crosshair 11` |
| Active normal solo run, 1.03 or later | `/cheats 1`, `/cheats 0` |
| Single player with cheats enabled | `/god`, `/buddha`, `/noclip`, `/heal`, `/mana` |
| Single player or host with cheats enabled | `/levelup` |

Cheats require active play and a living local character. The game enforces player and host restrictions. Numeric arguments require a single space and no leading zeros. Each submission gets an ID. Wait for the menu or gameplay before sending commands. The loading screen streams statistics, but commands expire after one second in the console queue. If no reply arrives in five seconds, the tool records a timeout and never resends automatically. A lost reply can still mean a toggle took effect. Check the game before trying again.

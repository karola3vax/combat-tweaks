// Vtable slot guard. Keep byte-identical in CS2AC, CS2FOW, CS2SC, Faceit-Levels, Combat-Tweaks and Server-Fixes.
//
// Hooks on ISource2Server use a vtable slot compiled in from the SDK header. CS2 2000950 inserted a virtual at
// slot 14, so GameFrame moved from 19 to 20 and a hook built for 19 landed on ApplyGameSettings and crashed the
// server, before the self-updater could download the fix. Gamedata cannot change a compiled slot, so before
// hooking, the plugin proves the slot holds the function it means.
//
// The proof: each function below loads its anchor string with lea r64,[rip+disp32] within its first 0x80 code
// bytes, and no other CSource2Server slot does. Derived from server.dll and libserver.so of CS2 2000915 to 2000950
// (GameFrame 19, the Steam pair 41 and 42; on 2000950 20, 42 and 43); tests/test_slot_guard_binaries.py repeats
// it on every saved build. Two int3 bytes in a row (padding) end the search: on Windows slot 54 is a short thunk
// that falls through into GameFrame's body, and without this stop it would match too.
//
// The same rule names one function in other interfaces' vtables (the anchors after the CSource2Server ones). A hooked
// function without an anchor of its own is proven by a bracket instead: the nearest anchored function on each side
// holds its own compiled slot, so no slot between them moved (see bracketed). Slots and anchors were derived from CS2
// 2000951; tests/test_slot_guard_binaries.py repeats it on every saved build.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace slot_guard
{

inline constexpr char k_game_frame[] = "GameFrame";
inline constexpr char k_steam_activated[] = "CSource2Server::GameServerSteamAPIActivated()\n";
inline constexpr char k_steam_deactivated[] = "CSource2Server::GameServerSteamAPIDeactivated()\n";
// ISource2GameClients (server): OnClientConnected, ClientFullyConnect, ClientDisconnect, StartHLTVServer,
// SendHLTVStatusMessage and CheckHltvPasswordMatch.
inline constexpr char k_client_connected[] = "player_connect";
inline constexpr char k_client_fully_connect[] = "player_connect_full";
inline constexpr char k_client_disconnect[] = "player_disconnect";
inline constexpr char k_start_hltv_server[] = "CSource2GameClients::StartHLTVServer: game event %s not found.\n";
inline constexpr char k_hltv_status_message[] = "hltv_message";
inline constexpr char k_hltv_password_match[] = "none";
// IGameEventManager2 (server): FireEvent.
inline constexpr char k_fire_event[] = "Game Event Fired: %s\n";
// CServerSideClientBase (engine2): CheckConnect, Create and UpdateUserSettings.
inline constexpr char k_client_check_connect[] = "Connection rejected by game\n";
inline constexpr char k_client_create[] = "userinfo";
inline constexpr char k_client_update_user_settings[] = "voice_loopback";
// INetworkServerService (engine2): Init and PrintSpawnGroupStatus.
inline constexpr char k_network_service_init[] = "ServerToClient";
inline constexpr char k_spawn_group_status[] = "No server loaded\n";
// Code bytes searched from the function start, and how far from the compiled slot a moved function is looked for.
inline constexpr std::size_t k_window = 0x80;
inline constexpr int k_radius = 8;

struct proof
{
	// The slot that holds the function, or -1 (not found, or found in more than one slot).
	int slot = -1;
	// The compiled slot itself holds it.
	bool compiled = false;
	// No slot holds it, and the compiled slot points outside the server module: another tool replaced that entry
	// without KHook, so the function cannot be checked (check_live only).
	bool foreign = false;
};

// True when the code at `code` loads `anchor` (with its NUL) in its first k_window bytes. readable(address, size)
// must say whether memory can be read; every read here is checked with it first.
template <typename Readable>
bool references(const void *code, const char *anchor, Readable &&readable)
{
	if (code == nullptr || !readable(code, k_window + 7)) return false;
	const auto *bytes = static_cast<const std::uint8_t *>(code);
	const std::size_t length = std::strlen(anchor) + 1;
	for (std::size_t i = 0; i < k_window; ++i)
	{
		if (bytes[i] == 0xCC && bytes[i + 1] == 0xCC) return false;
		if ((bytes[i] != 0x48 && bytes[i] != 0x4C) || bytes[i + 1] != 0x8D || (bytes[i + 2] & 0xC7) != 0x05) continue;
		std::int32_t displacement;
		std::memcpy(&displacement, bytes + i + 3, sizeof(displacement));
		const auto *target = reinterpret_cast<const void *>(
			reinterpret_cast<std::uintptr_t>(bytes + i + 7) + static_cast<std::intptr_t>(displacement));
		if (readable(target, length) && std::memcmp(target, anchor, length) == 0) return true;
	}
	return false;
}

// Finds the one slot within k_radius of the compiled slot that holds the function; two passing slots give none, even
// when one is the compiled slot (on Linux, nop padding lets a short function run into the next one's code).
// entry(vtable, slot) returns the function in a slot, seen through other plugins' hooks (KHook::FindOriginalVirtual).
template <typename Entry, typename Readable>
proof check(void **vtable, int compiled, const char *anchor, Entry &&entry, Readable &&readable)
{
	proof result;
	if (vtable == nullptr || compiled < 0) return result;
	const auto holds = [&](int slot)
	{
		return slot >= 0 && readable(vtable + slot, sizeof(void *)) && references(entry(vtable, slot), anchor, readable);
	};
	for (int slot = compiled - k_radius; slot <= compiled + k_radius; ++slot)
	{
		if (!holds(slot)) continue;
		if (result.slot >= 0) return {};
		result.slot = slot;
	}
	result.compiled = result.slot == compiled;
	return result;
}

// One end of a bracket: an anchored function's compiled slot, or k_table_start for the start of the vtable.
inline constexpr int k_table_start = -2;
struct anchored
{
	int slot;
	const char *anchor;
};

// True when the compiled slot lies strictly between two ends that each hold their own compiled slot (check() gives
// compiled), so no slot between them moved. An insert and a removal both between the two ends would cancel out
// unseen; no CS2 update so far has done that. An end whose compiled slot is unknown (-1) fails.
template <typename Entry, typename Readable>
bool bracketed(void **vtable, int compiled, anchored low, anchored high, Entry &&entry, Readable &&readable)
{
	if (vtable == nullptr || compiled < 0 || compiled <= low.slot || compiled >= high.slot) return false;
	if (low.slot != k_table_start && !check(vtable, low.slot, low.anchor, entry, readable).compiled) return false;
	return check(vtable, high.slot, high.anchor, entry, readable).compiled;
}

// The live checks (slot_guard.cpp): the vtable read through KHook, each read checked against this process's memory
// map.
proof check_live(void *instance, int compiled, const char *anchor);
bool bracketed_live(void *instance, int compiled, anchored low, anchored high);

} // namespace slot_guard

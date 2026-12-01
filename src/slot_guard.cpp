// Vtable slot guard, live side. Keep byte-identical in CS2AC, CS2FOW, CS2SC, Faceit-Levels, Combat-Tweaks and
// Server-Fixes.

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "slot_guard.h"

#include <khook.hpp>

#include <cstdio>
#include <vector>

#ifndef _WIN32
#include <dlfcn.h>
#endif

namespace slot_guard
{
namespace
{
#ifdef _WIN32
	bool readable(const void *address, std::size_t size)
	{
		auto cursor = reinterpret_cast<std::uintptr_t>(address);
		const std::uintptr_t end = cursor + size;
		if (end < cursor) return false;
		while (cursor < end)
		{
			MEMORY_BASIC_INFORMATION information {};
			if (VirtualQuery(reinterpret_cast<const void *>(cursor), &information, sizeof(information)) == 0) return false;
			const DWORD protect = information.Protect & 0xFF;
			const bool can_read = protect == PAGE_READONLY || protect == PAGE_READWRITE || protect == PAGE_WRITECOPY
				|| protect == PAGE_EXECUTE_READ || protect == PAGE_EXECUTE_READWRITE || protect == PAGE_EXECUTE_WRITECOPY;
			if (information.State != MEM_COMMIT || !can_read || (information.Protect & PAGE_GUARD) != 0) return false;
			cursor = reinterpret_cast<std::uintptr_t>(information.BaseAddress) + information.RegionSize;
		}
		return true;
	}
#else
	struct region
	{
		std::uintptr_t start, end;
	};

	// One snapshot per check: the server's modules stay mapped while the plugin loads.
	std::vector<region> readable_regions()
	{
		std::vector<region> regions;
		if (FILE *maps = std::fopen("/proc/self/maps", "r"))
		{
			char line[512];
			while (std::fgets(line, sizeof(line), maps))
			{
				unsigned long long start = 0, end = 0;
				char permissions[5] {};
				if (std::sscanf(line, "%llx-%llx %4s", &start, &end, permissions) == 3 && permissions[0] == 'r')
					regions.push_back({static_cast<std::uintptr_t>(start), static_cast<std::uintptr_t>(end)});
			}
			std::fclose(maps);
		}
		return regions;
	}

	bool readable_in(const std::vector<region> &regions, const void *address, std::size_t size)
	{
		auto cursor = reinterpret_cast<std::uintptr_t>(address);
		const std::uintptr_t end = cursor + size;
		if (end < cursor) return false;
		// The maps file is sorted, and touching regions may split one module mapping.
		for (const region &item : regions)
		{
			if (item.end <= cursor) continue;
			if (item.start > cursor) return false;
			cursor = item.end;
			if (cursor >= end) return true;
		}
		return false;
	}
#endif

	// The loaded module that holds an address, or null.
	const void *module_of(const void *address)
	{
#ifdef _WIN32
		HMODULE module = nullptr;
		return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			static_cast<LPCWSTR>(address), &module) ? module : nullptr;
#else
		Dl_info information {};
		return dladdr(address, &information) != 0 ? information.dli_fbase : nullptr;
#endif
	}
	// use(vtable, entry, can_read) on the instance's vtable, seen through other plugins' KHook hooks; a default Result
	// when the instance cannot be read.
	template <typename Result, typename Use>
	Result with_vtable(void *instance, Use &&use)
	{
		if (instance == nullptr || KHook::__exported__khook == nullptr) return {};
#ifdef _WIN32
		const auto can_read = [](const void *address, std::size_t size) { return readable(address, size); };
#else
		const std::vector<region> regions = readable_regions();
		const auto can_read = [&regions](const void *address, std::size_t size) { return readable_in(regions, address, size); };
#endif
		if (!can_read(instance, sizeof(void *))) return {};
		void **vtable = *static_cast<void ***>(instance);
		const auto entry = [](void **table, int slot) -> const void * { return KHook::FindOriginalVirtual(table, slot); };
		return use(vtable, entry, can_read);
	}
} // namespace

proof check_live(void *instance, int compiled, const char *anchor)
{
	return with_vtable<proof>(instance, [&](void **vtable, const auto &entry, const auto &can_read)
	{
		proof result = check(vtable, compiled, anchor, entry, can_read);
		if (result.slot < 0 && compiled >= 0 && can_read(vtable + compiled, sizeof(void *)))
		{
			const void *server = module_of(vtable);
			result.foreign = server != nullptr && module_of(entry(vtable, compiled)) != server;
		}
		return result;
	});
}

bool bracketed_live(void *instance, int compiled, anchored low, anchored high)
{
	return with_vtable<bool>(instance, [&](void **vtable, const auto &entry, const auto &can_read)
	{
		return bracketed(vtable, compiled, low, high, entry, can_read);
	});
}

} // namespace slot_guard

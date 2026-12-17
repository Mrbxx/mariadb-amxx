// vim: set ts=4 sw=4 tw=99 noet:
//
// AMX Mod X, based on AMX Mod by Aleksander Naszko ("OLO").
// Copyright (C) The AMX Mod X Development Team.
//
// This software is licensed under the GNU General Public License, version 3 or higher.
// Additional exceptions apply. For full license details, see LICENSE.txt or visit:
//     https://alliedmods.net/amxmodx-license

#include "handles.h"

#include <deque>
#include <vector>

static const unsigned int IndexBits = 20;
static const unsigned int IndexMask = (1u << IndexBits) - 1;
static const unsigned int GenerationMask = (1u << (31 - IndexBits)) - 1;

struct Slot {
	void *ptr;
	FREEHANDLE func;
	HandleType type;
	bool used;
	unsigned int generation;
};

static std::vector<Slot> g_Slots;
static std::deque<unsigned int> g_FreeSlots;

static Slot *Find(unsigned int num)
{
	unsigned int index = num & IndexMask;
	if (index == 0 || index > g_Slots.size())
		return nullptr;

	Slot &slot = g_Slots[index - 1];
	return slot.used && slot.generation == num >> IndexBits ? &slot : nullptr;
}

unsigned int MakeHandle(void *ptr, HandleType type, FREEHANDLE func)
{
	if (g_FreeSlots.empty()) {
		if (g_Slots.size() >= IndexMask) {
			if (func)
				func(ptr);
			return 0;
		}
		g_Slots.push_back({ ptr, func, type, true, 0 });
		return static_cast<unsigned int>(g_Slots.size());
	}

	unsigned int index = g_FreeSlots.front();
	g_FreeSlots.pop_front();
	Slot &slot = g_Slots[index - 1];
	slot = { ptr, func, type, true, (slot.generation + 1) & GenerationMask };
	return slot.generation << IndexBits | index;
}

void *GetHandle(unsigned int num, HandleType type)
{
	const Slot *slot = Find(num);
	return slot && slot->type == type ? slot->ptr : nullptr;
}

bool FreeHandle(unsigned int num)
{
	Slot *found = Find(num);
	if (!found)
		return false;

	Slot slot = *found;
	found->used = false;
	g_FreeSlots.push_back(num & IndexMask);
	if (slot.func)
		slot.func(slot.ptr);
	return true;
}

void FreeAllHandles(HandleType type)
{
	for (size_t i = 0; i < g_Slots.size(); i++) {
		if (g_Slots[i].used && g_Slots[i].type == type)
			FreeHandle(g_Slots[i].generation << IndexBits | static_cast<unsigned int>(i + 1));
	}
}

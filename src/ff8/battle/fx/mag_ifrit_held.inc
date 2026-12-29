/****************************************************************************/
//    Copyright (C) 2026 HobbitDur                                          //
//                                                                          //
//    This file is part of FFNx                                             //
//                                                                          //
//    FFNx is free software: you can redistribute it and/or modify          //
//    it under the terms of the GNU General Public License as published by  //
//    the Free Software Foundation, either version 3 of the License         //
//                                                                          //
//    FFNx is distributed in the hope that it will be useful,               //
//    but WITHOUT ANY WARRANTY; without even the implied warranty of        //
//    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         //
//    GNU General Public License for more details.                          //
/****************************************************************************/

// 30 fps part of mag_ifrit.cpp: held frames of the clone and its held-frame notes (included at the end
// of mag_ifrit.cpp)
//
// Ifrit is the reference clone: the engine draws its held frames. One draw differs from the original: the fire
// columns' first tick is not drawn (draw_FireColumns).

namespace ff8fx
{
namespace gfc
{
namespace ifrit
{
	// held frames of the clone: the engine's (gfc_engine_held.inc)
	static bool Ready() { return HeldReady(g_ifrit); }
	static void Frame(int num, int den) { HeldFrame(g_ifrit, num, den); }
	static bool Camera(int num, int den, int16_t world[3], int16_t lookat[3]) { return HeldCamera(g_ifrit, num, den, world, lookat); }

	// The fire columns (bone 5150, script 0x10E2: draw 2, shapes 5 -> 6 -> 7) appear on the tick the camera starts
	// shooting up from Ifrit's back. On that tick it is still down among them, and they smear over the whole picture
	// for one tick (the original game too). They are drawn from the next tick on, seen from above. Their first tick:
	// first shape pair, weight 0 (the weight bone starts moving after it, and never comes back to 0 with that pair).
	static VoidFn g_mesh_scaled = nullptr;   // the engine's draw 2
	static bool g_columns_first = false;     // ... on the last real tick: its held frames leave them out too
	static void __cdecl draw_FireColumns()
	{
		const uint8_t *shapes = PTR(CUR(), 0xBC);
		if (S16(CUR(), 0x12) == 5150 && shapes != nullptr)
		{
			if (!held_active()) g_columns_first = S16(shapes, 2) == 5 && S16(blob::GetBone(S16(shapes, 0)), 0x94) == 0;
			if (g_columns_first) return;
		}
		g_mesh_scaled();
	}
}
}

	static void register_gfc_ifrit_held()
	{
		using namespace gfc;
		mark_held(0xB25DF0);
		ifrit::g_mesh_scaled = ifrit::g_ifrit.draw[2];
		ifrit::g_ifrit.draw[2] = ifrit::draw_FireColumns;
		register_module_held(201, ifrit::Ready, ifrit::Frame);
		register_module_camera(201, ifrit::Camera);
	}
}

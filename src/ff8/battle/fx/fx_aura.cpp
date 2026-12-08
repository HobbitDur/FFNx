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

// The limit break aura (engine code 0x573800..0x574250, outside every effect module): the column of light, the rings and
// the beams that run to a character when its limit break starts (kind 2 of HitEffect_QueueFunctionTask 0x571840, palette
// 0x3B27) and before Squall's finisher (kind 3, palette 0x3C67). Its spawner 0x573800 puts them into the hit-effect queue
// (TASK_QUEUE 0x209FAA8, 0x24-byte nodes). Nothing is ported: the original code runs on real ticks. This file is its 30 fps
// layer only.
//
//   Beam   0x573C40 - shared sequence 6 stretched along its motion: position +0x10 / +0x12 / +0x14, velocity +0x18..+0x1C,
//                     scale +0x22 / +0x20 (fixed), sequence frame +0x16, ticks left +0x0C, delay +0x0E.
//   Glow   0x573DF0 - prim model 7: x / z scale +0x1C (step +0x1E), fading with its counter +0x0C.
//   Ring   0x573F40 - prim model 2: y angle +0x18 (step +0x1A), x / z scale +0x1C (step +0x1E), y scale +0x20 (step +0x22).
//   Column 0x5740D0 - prim model 3: y angle +0x18 (fixed), x / z scale +0x1C (step +0x1E), y scale +0x20 (step +0x22), delay
//                     +0x0E.
// Every one draws THEN updates, and only draws while the effects are paused (battle_to_update_flags bit 0). A held frame
// draws a node num / den of the way from the node as drawn to the node the update left, through the held frame's camera:
//   Glow, Ring, Column - their draw again (ModelMatrix, Header, RenderPrimModel: the part of the original before its paused
//                        test) with the angle, the scales and the fade half way. The fade must go with the scales: with
//                        the growth alone half way the light got brighter on every held frame and darker on the next.
//   Beam               - the original code on a copy of the node with its position half way and the paused bit set (it draws
//                        and changes nothing); its sequence frame switches on the real frame.
// The GTE state (but its projection registers: this frame's) and the Field_Alloc scratch are those the real draw started
// with, the packets go to a private buffer.

#include "mag_common.h"

#ifdef FF8_FX_HELD
namespace ff8fx
{
namespace aura
{
	using namespace eng;
	using namespace magc;

	static const uint32_t ORIG_Beam = 0x573C40, ORIG_Glow = 0x573DF0, ORIG_Ring = 0x573F40, ORIG_Column = 0x5740D0;
	static const uint32_t NODE = 0x24, SCRATCH = 0x100;
	static const uint32_t GTE_PROJ = 0x1CA927C + 24 * 4, GTE_PROJ_SIZE = 7 * 4; // OFX, OFY, H, DQA, DQB, ZSF3, ZSF4
	inline uint32_t &PacketCursor() { return var<uint32_t>(0x1D8E054); }
	typedef uint32_t (__cdecl *TaskFn)(TaskNode *);

	struct Rec
	{
		const void *node;
		uint32_t tick, orig;       // g_eq_tick of the draw (older entries are free slots), task function
		uint8_t copy[NODE];        // the node as drawn
		uint8_t next[NODE];        // the node its update left
		uint8_t scratch[SCRATCH];  // Field_Alloc scratch the draw started with
		uint8_t gte[GTE_DATA_SIZE + GTE_CTRL_SIZE];
		uint32_t pkt_need, pkt_off; // packet bytes the real draw wrote, their copy in g_pkt_memo
	};
	static const int REC_MAX = 300; // the queue's nodes
	static Rec g_rec[REC_MAX];
	static int g_nrec = 0;
	static uint32_t g_tick = 0xFFFFFFFFu;
	static uint8_t g_pkt_memo[0x40000], g_held_pkt[0x80000];
	static uint32_t g_memo_used = 0, g_held_used = 0, g_held_tick = 0xFFFFFFFFu;
	static int g_held_num = -1;

	// ------------------------------------------------------------------ glow / ring / column: their draw
	static void ModelMatrix(uint32_t orig, const uint8_t *n)
	{
		int16_t ang[4] = { 0, orig == ORIG_Glow ? (int16_t)0 : *(const int16_t *)(n + 0x18), 0, 0 };
		Mat4x3 m;
		BuildRotationMatrixFromAngles(ang, &m);
		for (int k = 0; k < 3; k++) m.t[k] = *(const int16_t *)(n + 0x10 + 2 * k);
		const int32_t xz = *(const int16_t *)(n + 0x1C);
		int32_t sv[3] = { xz, orig == ORIG_Glow ? 0x1000 : *(const int16_t *)(n + 0x20), xz };
		Scale3DMatrix(&m, sv);
		ComposeAffineTransform(&Camera(), &m, &m);
		GteSetRotMatrix(&m);
		GteSetTransVector(&m);
	}

	// model, palette, mode, then the fade to black from its first fading tick
	static void Header(uint32_t orig, uint8_t *h, const uint8_t *n)
	{
		const int32_t c = *(const int16_t *)(n + 0xC);
		const int model = orig == ORIG_Glow ? 7 : orig == ORIG_Ring ? 2 : 3;
		const int32_t first = orig == ORIG_Glow ? 0 : orig == ORIG_Ring ? 10 : 4, step = orig == ORIG_Glow ? 292 : orig == ORIG_Ring ? 256 : 409;
		const uint32_t mode = orig == ORIG_Glow ? 0x33 : orig == ORIG_Ring ? 0x230 : 0x233;
		*(uint32_t *)h = fn<uint32_t (__cdecl *)(int)>(0x571240)(model);
		if (orig == ORIG_Ring) *(uint32_t *)(h + 0x14) = 0x3AE7;
		if (orig == ORIG_Column) *(uint32_t *)(h + 0x14) = *(const uint16_t *)(n + 0x16);
		*(uint32_t *)(h + 0x1C) = mode;
		if (c < first) return;
		h[0xA] = h[9] = h[8] = 0;
		*(uint32_t *)(h + 0x1C) = mode | 0xC0;
		*(int32_t *)(h + 0xC) = (c - first) * step;
	}

	// a real tick: the original code, its node noted before and after
	static uint32_t Run(uint32_t orig, TaskNode *n)
	{
		if (g_tick != g_eq_tick)
		{
			g_tick = g_eq_tick;
			g_nrec = 0;
			g_memo_used = 0;
		}
		Rec *r = g_nrec < REC_MAX ? &g_rec[g_nrec] : nullptr;
		const uint32_t p0 = PacketCursor();
		if (r)
		{
			r->node = n;
			r->tick = g_eq_tick;
			r->orig = orig;
			memcpy(r->copy, n, NODE);
			if (const uint8_t *s = var<uint8_t *>(0x1D999C4)) memcpy(r->scratch, s, SCRATCH);
			memcpy(r->gte, (const void *)GTE_DATA, GTE_DATA_SIZE);
			memcpy(r->gte + GTE_DATA_SIZE, (const void *)GTE_CTRL, GTE_CTRL_SIZE);
		}
		const uint32_t ret = fn<TaskFn>(orig)(n);
		const uint32_t p1 = PacketCursor();
		if (r && p1 > p0 && p1 - p0 <= sizeof(g_pkt_memo) - g_memo_used)
		{
			memcpy(r->next, n, NODE);
			r->pkt_need = p1 - p0;
			r->pkt_off = g_memo_used;
			memcpy(g_pkt_memo + g_memo_used, (const void *)p0, r->pkt_need);
			g_memo_used += r->pkt_need;
			g_nrec++;
		}
		return ret;
	}
	static uint32_t __cdecl BeamTask(TaskNode *n) { return Run(ORIG_Beam, n); }
	static uint32_t __cdecl GlowTask(TaskNode *n) { return Run(ORIG_Glow, n); }
	static uint32_t __cdecl RingTask(TaskNode *n) { return Run(ORIG_Ring, n); }
	static uint32_t __cdecl ColumnTask(TaskNode *n) { return Run(ORIG_Column, n); }

	// the node of `orig` drawn num / den of the way to its next tick
	static bool HeldDraw(uint32_t orig, const void *node, int num, int den)
	{
		if (g_tick != g_eq_tick || den <= 0) return false;
		const Rec *r = nullptr;
		for (int i = 0; i < g_nrec && !r; i++)
			if (g_rec[i].node == node && g_rec[i].orig == orig) r = &g_rec[i];
		if (!r) return false;
		if (g_held_tick != g_eq_tick || g_held_num != num)
		{
			g_held_tick = g_eq_tick;
			g_held_num = num;
			g_held_used = 0;
		}
		const uint32_t room = r->pkt_need * 2 + 0x400; // (an in-between model may keep a few more faces than the real one)
		if (g_held_used + room > sizeof(g_held_pkt)) return false;
		uint8_t *buf = g_held_pkt + g_held_used;
		memcpy(buf, g_pkt_memo + r->pkt_off, r->pkt_need);
		alignas(4) uint8_t m[NODE];
		memcpy(m, r->copy, NODE);
		static const int BEAM[] = { 0x10, 0x12, 0x14, 0 }, GLOW[] = { 0x1C, 0 }, RING[] = { 0x18, 0x1C, 0x20, 0 }, COLUMN[] = { 0x1C, 0x20, 0 };
		for (const int *f = orig == ORIG_Beam ? BEAM : orig == ORIG_Glow ? GLOW : orig == ORIG_Ring ? RING : COLUMN; *f; f++)
			*(int16_t *)(m + *f) = lerp16(*(const int16_t *)(r->copy + *f), *(const int16_t *)(r->next + *f), num, den);
		uint32_t end;
		{
			HeldScope scope(PacketCursor(), buf, room, 0);
			uint8_t proj[GTE_PROJ_SIZE];
			memcpy(proj, (const void *)GTE_PROJ, sizeof(proj));
			memcpy((void *)GTE_DATA, r->gte, GTE_DATA_SIZE);
			memcpy((void *)GTE_CTRL, r->gte + GTE_DATA_SIZE, GTE_CTRL_SIZE);
			memcpy((void *)GTE_PROJ, proj, sizeof(proj));
			if (uint8_t *s = var<uint8_t *>(0x1D999C4)) memcpy(s, r->scratch, SCRATCH);
			if (orig == ORIG_Beam)
			{
				uint32_t &flags = var<uint32_t>(0x1D96A9C);
				const uint32_t saved = flags;
				flags |= 1; // effects paused: draw only
				fn<TaskFn>(orig)((TaskNode *)m);
				flags = saved;
			}
			else
			{
				ModelMatrix(orig, m);
				uint8_t *h = (uint8_t *)FieldAlloc(0x58), next[0x58];
				memcpy(next, h, sizeof(next));
				Header(orig, h, m);
				Header(orig, next, r->next);
				LerpPrimFade(h, next, num, den); // (the same mode only: held where it switches)
				PacketCursor() = RenderPrimModel(h, RenderOT(), 2, PacketCursor());
				FieldFree(0x58);
			}
			end = PacketCursor();
		}
		const uint32_t used = end > (uint32_t)buf ? end - (uint32_t)buf : 0;
		g_held_used += used < room ? used : room;
		return true;
	}
}

	void register_fx_aura()
	{
		static const struct { uint32_t orig; void *port; const char *name; } TASKS[] = {
			{ aura::ORIG_Beam, (void *)aura::BeamTask, "aura 573C40 LimitAura_Beam" },
			{ aura::ORIG_Glow, (void *)aura::GlowTask, "aura 573DF0 LimitAura_Glow" },
			{ aura::ORIG_Ring, (void *)aura::RingTask, "aura 573F40 LimitAura_Ring" },
			{ aura::ORIG_Column, (void *)aura::ColumnTask, "aura 5740D0 LimitAura_Column" },
		};
		for (const auto &t : TASKS)
		{
			register_port(t.orig, t.port, t.name, 0);
			register_eq_task(t.orig, aura::HeldDraw);
			mark_held(t.orig);
			keep_ended(t.orig);
		}
	}
}
#endif

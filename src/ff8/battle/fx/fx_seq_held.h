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

// 30 fps layer: a flipbook (a sprite sequence) between two of its frames, as a one-frame sequence of its own for the
// game's sequence code (InitEffectSequenceFromData). Used by the generic effect sprites (fx_sprite_held.inc) and by the
// Renzokuken effects' particles.

#pragma once

#include "fx_held.h"
#include <string.h>

namespace ff8fx
{
namespace seqframe
{
	// held frames cross-fade the prims a frame switch replaces (additive prims only); false: frame N's picture is kept
	static const bool CROSS_FADE = true;

	// a prim of a sequence frame (EffectSprite_EmitFramePrims 0x571DC0)
#pragma pack(push, 1)
	struct SeqPrim
	{
		uint8_t w, intensity, h, code; // half extents x 1/8, intensity (the colour, x the header's RGB / 128), gpu code
		uint8_t u0, v0;
		uint16_t clut;
		int16_t ox, oy;                // centre offset
		int16_t angle;                 // flags 0xC00: rotated and scaled
		uint16_t flags;                // bits 0..8 tpage, 0xC00 rotation + scale, bits 12..15 palette select byte
		int16_t sx, sy;
	};
#pragma pack(pop)
	static_assert(sizeof(SeqPrim) == 20, "sequence prim");
	static const int MAX_PRIMS = 64; // per frame (the table's largest frame has 15)

	// the in-between frame as a one-frame sequence: header, frame count, frame table {0x10, the real next offset}, frame
	static const uint32_t SEQ_BYTES = 0x14 + 2 * MAX_PRIMS * sizeof(SeqPrim);

	inline int16_t Mid16(int16_t a, int16_t b, int num, int den) { return (int16_t)(a + (int16_t)(b - a) * num / den); }

	inline bool SameImage(const SeqPrim &a, const SeqPrim &b)
	{
		return a.w == b.w && a.h == b.h && a.code == b.code && a.u0 == b.u0 && a.v0 == b.v0 && a.clut == b.clut && a.flags == b.flags;
	}

	// semi-transparent, modulated (not raw), tpage mode 1 / 2 / 3 (B + F, B - F, B + F / 4): its light is linear in its
	// intensity, so two draws at complementary intensities add up to the in-between
	inline bool Linear(const SeqPrim &p)
	{
		const int abr = (p.flags >> 5) & 3;
		return (p.code & 2) && !(p.code & 1) && abr != 0;
	}

	inline uint8_t Scaled(uint8_t v, int num, int den) { return (uint8_t)((int32_t)v * num / den); }

	inline bool SamePlace(const SeqPrim &a, const SeqPrim &b)
	{
		const int32_t dx = (int32_t)a.ox - b.ox, dy = (int32_t)a.oy - b.oy;
		return dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1;
	}

	// A[i] may become b on the next frame unless b sits where another prim of frame N already is while A[i] is elsewhere:
	// b is then that prim's next image (a flipbook playing in place), not A[i] moving there. Table entry 13 (the gunblade
	// crit smoke) has three puffs at fixed places whose images rotate between them each frame (frame 8: (192,64) at A,
	// (128,64) at B; frame 9: (192,64) at B, (128,64) at C): pairing by image slid each puff half-way into the next puff's
	// place on held frames and halved the rest, so the lobes jumped and dimmed at 15 Hz
	inline bool Pairable(const SeqPrim *A, int na, int i, const SeqPrim &b)
	{
		if (SamePlace(A[i], b)) return true;
		for (int k = 0; k < na; k++)
			if (k != i && SamePlace(A[k], b)) return false;
		return true;
	}

	// frame `frame` of seq as a one-frame sequence in out_seq (SEQ_BYTES; frame index 0), num / den of the way to the next frame when
	// step; false when the frame does not read as one the held draw can rebuild (more than MAX_PRIMS prims). fade false: the
	// prims a frame switch replaces keep frame N's picture instead of cross-fading (stacked draws, fx_sprite_held.inc)
	inline bool BuildFrame(uint8_t *out_seq, const uint8_t *seq, int frame, bool step, int num, int den, bool fade = true)
	{
		if (!seq || frame < 0 || frame > 0x4000) return false;
		const uint16_t *offs = (const uint16_t *)(seq + 0xA);
		const uint32_t ca = *(const uint32_t *)(seq + offs[frame]);
		const int na = (int)(ca & 0x7FFFFFFF);
		if (na > MAX_PRIMS) return false;
		const SeqPrim *A = (const SeqPrim *)(seq + offs[frame] + 4);
		const int16_t next = (int16_t)offs[frame + 1];
		const SeqPrim *B = nullptr;
		int nb = 0;
		bool xfade = false;
		if (step && num > 0 && next >= 0)
		{
			const uint32_t cb = *(const uint32_t *)(seq + (uint16_t)next);
			nb = (int)(cb & 0x7FFFFFFF);
			if (nb <= MAX_PRIMS)
			{
				B = (const SeqPrim *)(seq + (uint16_t)next + 4);
				xfade = CROSS_FADE && fade && (ca >> 31) == (cb >> 31); // same draw-mode flag (the extra draw-mode prims)
			}
			else nb = 0;
		}
		memcpy(out_seq, seq, 10); // header (palette select bytes) and frame count, as the real data
		*(uint16_t *)(out_seq + 0xA) = 0x10;
		*(uint16_t *)(out_seq + 0xC) = offs[frame + 1];
		*(uint16_t *)(out_seq + 0xE) = 0;
		SeqPrim *out = (SeqPrim *)(out_seq + 0x14);
		int n = 0;
		int match[MAX_PRIMS];
		bool used[MAX_PRIMS] = {};
		for (int i = 0; i < na; i++)
		{
			match[i] = -1;
			if (B && i < nb && SameImage(A[i], B[i]) && Pairable(A, na, i, B[i]))
			{
				match[i] = i;
				used[i] = true;
			}
		}
		for (int i = 0; B && i < na; i++)
		{
			if (match[i] >= 0) continue;
			int best = -1, bd = 0x7FFFFFFF;
			for (int j = 0; j < nb; j++)
			{
				if (used[j] || !SameImage(A[i], B[j]) || !Pairable(A, na, i, B[j])) continue;
				const int32_t dx = (int32_t)A[i].ox - B[j].ox, dy = (int32_t)A[i].oy - B[j].oy;
				const int32_t d = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
				if (d < bd) { bd = d; best = j; }
			}
			if (best >= 0)
			{
				match[i] = best;
				used[best] = true;
			}
		}
		for (int i = 0; i < na; i++)
		{
			SeqPrim p = A[i];
			if (B && match[i] >= 0)
			{
				const SeqPrim &b = B[match[i]];
				p.intensity = (uint8_t)lerp_i(p.intensity, b.intensity, num, den);
				p.ox = Mid16(p.ox, b.ox, num, den);
				p.oy = Mid16(p.oy, b.oy, num, den);
				p.angle = (int16_t)(p.angle + ((((int32_t)b.angle - p.angle + 2048) & 4095) - 2048) * num / den);
				p.sx = Mid16(p.sx, b.sx, num, den);
				p.sy = Mid16(p.sy, b.sy, num, den);
			}
			else if (xfade && Linear(p))
			{
				p.intensity = Scaled(p.intensity, den - num, den);
				if (!p.intensity) continue;
			}
			out[n++] = p;
		}
		for (int j = 0; xfade && j < nb; j++)
		{
			if (used[j] || !Linear(B[j])) continue;
			SeqPrim p = B[j];
			p.intensity = Scaled(p.intensity, num, den);
			if (!p.intensity) continue;
			out[n++] = p;
		}
		*(uint32_t *)(out_seq + 0x10) = (ca & 0x80000000u) | (uint32_t)n;
		return true;
	}

	// The lives (sequence frames) a particle pool drew on the tick, and whether a particle of life l goes toward its next frame
	// on held frames. Not in a steady stream (the life before it is there too, or for a new one the life after it): the next
	// tick's births take the places the others leave, so the light stays as it is; with every particle half way to its next
	// frame and no new one yet, the stream dimmed on each held frame (Renzokuken vs X-ATM092: 4 debris per tick).
	struct Lives
	{
		uint32_t bits = 0;
		void add(int life) { if (life >= 0 && life < 32) bits |= 1u << life; }
		bool steps(int l) const
		{
			if (l < 0 || l >= 31) return true;
			return !(bits & (l == 0 ? 2u : 1u << (l - 1)));
		}
	};

	// draw header h: frame `frame` of the sequence seq, num / den of the way to the next one when step (the next tick draws
	// it). A glow that shrinks from frame to frame and only moved on held frames swelled on each of them (the Renzokuken
	// debris: the explosion flickered). The frame as it is when it does not read as one the held draw can rebuild. The
	// draw reads it at once: one buffer is enough.
	inline void SetFrame(uint8_t *h, const void *seq, int16_t frame, bool step, int num, int den)
	{
		static uint8_t mid[SEQ_BYTES];
		if (step && num > 0 && BuildFrame(mid, (const uint8_t *)seq, frame, true, num, den))
		{
			*(const void **)h = mid;
			*(int16_t *)(h + 4) = 0;
			return;
		}
		*(const void **)h = seq;
		*(int16_t *)(h + 4) = frame;
	}
}
}

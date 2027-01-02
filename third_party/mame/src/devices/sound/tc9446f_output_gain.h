// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "emu.h"

#include <deque>

// HIRAKU collects decoder PCM before MAME's output routes. Apply the
// firmware-controlled gain at the stream's sample boundaries, without
// changing when the decoder updates or requests MP3 data.
class tc9446f_output_gain
{
public:
	void write(attotime when, float gain)
	{
		if (!m_changes.empty() && m_changes.back().when == when)
			m_changes.back().gain = gain;
		else if (gain != (m_changes.empty() ? m_gain : m_changes.back().gain))
			m_changes.push_back({when, gain});
	}

	// Predictions use the same history but only a real stream update retires it.
	// index_at uses the rate of the stream being rendered (including old-rate
	// samples when a decoder changes rate).
	template<typename IndexAt>
	void apply(float *l, float *r, size_t from, size_t to, u64 start,
			   IndexAt index_at, bool retire)
	{
		if (from >= to)
			return;

		float gain = m_gain;
		size_t cursor = from, consumed = 0;
		auto scale_to = [&](size_t end) {
			if (gain != 1.0f)
				for (size_t i = cursor; i < end; i++)
				{
					l[i] *= gain;
					r[i] *= gain;
				}
			cursor = end;
		};

		for (const auto &change : m_changes)
		{
			const u64 at = index_at(change.when);
			if (at >= start + to)
				break;
			if (at > start + cursor)
				scale_to(static_cast<size_t>(at - start));
			gain = change.gain;
			consumed++;
		}
		scale_to(to);
		if (retire)
		{
			m_gain = gain;
			while (consumed)
			{
				m_changes.pop_front();
				consumed--;
			}
		}
	}

private:
	struct change { attotime when; float gain; };
	float m_gain = 1.0f;
	std::deque<change> m_changes;
};

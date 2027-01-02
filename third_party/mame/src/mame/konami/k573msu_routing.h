// license:BSD-3-Clause
#pragma once

#include <array>
#include <cstdint>

namespace k573msu_routing {

inline constexpr std::array<std::uint16_t, 4> control_addresses{0x4c, 0x4e, 0x54, 0x56};

constexpr bool is_register(unsigned addr)
{
	return addr == 0x40 || addr == 0x50 || addr == 0x52 || addr == 0x5e ||
		addr == 0x4c || addr == 0x4e || addr == 0x54 || addr == 0x56;
}

struct registers
{
	std::uint16_t status;
	std::array<std::uint16_t, 2> routing;
	std::uint16_t sources;
	std::array<std::uint16_t, 4> control;
};

// Byte offsets, not the word offsets used by fpga_dsp_write.
// Decode the existing device's cached words; do not change its write semantics.
constexpr registers read_registers(const std::uint32_t (&shadow)[0x100])
{
	const auto word = [&shadow](unsigned addr) {
		return static_cast<std::uint16_t>(shadow[addr / 2]);
	};
	registers result{word(0x40), {word(0x50), word(0x52)}, word(0x5e), {}};
	for (unsigned i = 0; i < result.control.size(); ++i)
		result.control[i] = word(control_addresses[i]);
	return result;
}

struct channel
{
	std::array<std::uint8_t, 4> routing_fields; // most significant field first
	std::uint8_t source;
	std::uint16_t control;
	bool fifo_enabled;
};

struct state
{
	std::array<channel, 4> channels;
	std::array<std::uint8_t, 4> candidate_groups; // index = selected source; mask = members
};

constexpr state decode(const registers &regs)
{
	state result{};
	for (unsigned i = 0; i < result.channels.size(); ++i) {
		auto &ch = result.channels[i];
		const auto routing_byte = (regs.routing[i / 2] >> (i % 2 ? 0 : 8)) & 0xff;
		for (unsigned field = 0; field < ch.routing_fields.size(); ++field)
			ch.routing_fields[field] = static_cast<std::uint8_t>((routing_byte >> (6 - 2 * field)) & 3);
		ch.source = static_cast<std::uint8_t>((regs.sources >> (12 - 4 * i)) & 3);
		ch.control = regs.control[i];
		ch.fifo_enabled = (ch.control & 0x100) != 0;
	}

	// Observed session pattern, not a confirmed hardware mixer rule:
	// mode 3 references itself and at least one *other* mode-2 index selects it.
	// A stale selector, a solo mode-3 index or FIFO enable alone is insufficient.
	for (unsigned i = 0; i < result.channels.size(); ++i) {
		const auto &source = result.channels[i];
		if (source.routing_fields[0] != 3 || source.source != i)
			continue;

		unsigned mask = 0;
		for (unsigned j = 0; j < result.channels.size(); ++j) {
			const auto &member = result.channels[j];
			if (j != i && member.routing_fields[0] == 2 && member.source == i)
				mask |= 1U << j;
		}
		if (mask)
			result.candidate_groups[i] = static_cast<std::uint8_t>(mask | (1U << i));
	}
	return result;
}

} // namespace k573msu_routing

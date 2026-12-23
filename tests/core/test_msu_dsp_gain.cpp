// SPDX-License-Identifier: GPL-3.0-only
#include "sound/tc9446f_output_gain.h"

#include <array>
#include <cstdio>

namespace {
int failures = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #c); ++failures; } } while (0)

// The shim updates through the current sample (index_at includes that sample).
// Use exact 1 kHz / 2 kHz boundaries in this synthetic fixture.
u64 at_1k(attotime t) { return static_cast<u64>(t.seconds()) * 1000 + t.attoseconds() / 1'000'000'000'000'000 + 1; }
u64 at_2k(attotime t) { return static_cast<u64>(t.seconds()) * 2000 + t.attoseconds() / 500'000'000'000'000 + 1; }

void test_render_and_prediction()
{
    tc9446f_output_gain gain;
    gain.write(attotime::from_msec(2), 0.5f);
    gain.write(attotime::from_msec(4), 0.0f);
    gain.write(attotime::from_msec(6), 1.0f);

    std::array<float, 8> l, r;
    l.fill(1.0f);
    r.fill(-1.0f);
    gain.apply(l.data(), r.data(), 0, 4, 0, at_1k, false);
    gain.apply(l.data(), r.data(), 4, 8, 0, at_1k, false);
    const std::array<float, 8> expected{1, 1, 1, 0.5f, 0.5f, 0, 0, 1};
    CHECK(l == expected);
    for (size_t i = 0; i < r.size(); i++) CHECK(r[i] == -expected[i]);

    // The pending actual callback still has the full gain history.
    l.fill(1.0f);
    r.fill(-1.0f);
    gain.apply(l.data(), r.data(), 0, 8, 0, at_1k, true);
    CHECK(l == expected);
    for (size_t i = 0; i < r.size(); i++) CHECK(r[i] == -expected[i]);

    // A write exactly at the end boundary applies to the next chunk.
    gain.write(attotime::from_msec(9), 0.0f);
    l.fill(1.0f);
    r.fill(-1.0f);
    gain.apply(l.data(), r.data(), 0, 2, 8, at_1k, true);
    CHECK(l[0] == 1 && l[1] == 1 && r[0] == -1 && r[1] == -1);
    l.fill(1.0f);
    r.fill(-1.0f);
    gain.apply(l.data(), r.data(), 0, 8, 10, at_1k, true);
    for (size_t i = 0; i < l.size(); i++) CHECK(l[i] == 0 && r[i] == 0);
}

void test_rate_and_same_time_writes()
{
    tc9446f_output_gain gain;
    gain.write(attotime::from_msec(5), 0.0f);
    gain.write(attotime::from_msec(5), 0.5f);
    gain.write(attotime::from_msec(6), 0.5f);

    std::array<float, 5> l, r;
    l.fill(1.0f);
    r.fill(-1.0f);
    gain.apply(l.data(), r.data(), 0, 4, 0, at_1k, true);
    CHECK(l[0] == 1 && l[3] == 1 && r[3] == -1);

    l.fill(1.0f);
    r.fill(-1.0f);
    // Render at the new rate. The gain change at 5 ms is now index 11.
    gain.apply(l.data(), r.data(), 0, 5, 9, at_2k, true);
    CHECK((l == std::array<float, 5>{1, 1, 0.5f, 0.5f, 0.5f}));
    CHECK((r == std::array<float, 5>{-1, -1, -0.5f, -0.5f, -0.5f}));

    // Other decoders retain their own independent gain.
    tc9446f_output_gain other;
    l.fill(1.0f);
    r.fill(-1.0f);
    other.apply(l.data(), r.data(), 0, 5, 14, at_2k, true);
    CHECK((l == std::array<float, 5>{1, 1, 1, 1, 1}));
}

void test_prediction_after_write()
{
    tc9446f_output_gain gain;
    std::array<float, 5> l, r;
    l.fill(1.0f);
    r.fill(-1.0f);
    gain.apply(l.data(), r.data(), 0, 3, 0, at_1k, false);

    // A later command must not rescale the earlier predicted samples.
    gain.write(attotime::from_msec(2), 0.25f);
    gain.apply(l.data(), r.data(), 3, 5, 0, at_1k, false);
    CHECK((l == std::array<float, 5>{1, 1, 1, 0.25f, 0.25f}));
    CHECK((r == std::array<float, 5>{-1, -1, -1, -0.25f, -0.25f}));

    l.fill(1.0f);
    r.fill(-1.0f);
    gain.apply(l.data(), r.data(), 0, 5, 0, at_1k, true);
    CHECK((l == std::array<float, 5>{1, 1, 1, 0.25f, 0.25f}));
}
}

int main()
{
    test_render_and_prediction();
    test_rate_and_same_time_writes();
    test_prediction_after_write();
    printf("MSU DSP output gain: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}

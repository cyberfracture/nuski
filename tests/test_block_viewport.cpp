// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/richtext/block_viewport.h>

#include <cstdlib>
#include <limits>
#include <random>

namespace {
void check(bool ok) { if (!ok) std::abort(); }
void edges() {
    nuski::richtext::BlockViewport view;
    check(view.blockAt(0) == 0);
    double heights[] = {0, 10, 0, 5, 6};
    view.reset(heights);
    check(view.blockAt(-1) == 1);
    check(view.blockAt(10) == 3);
    check(view.blockAt(21) == 5);
    check(view.visible(0, 10).end == 2);
    check(view.visible(10, 5).end == 4);
    check(view.visible(12, 1, 3).first == 1);
    check(view.visible(12, 1, 3).end == 5);
    check(view.visible(30, 10).first == 5);
    view.measure(2, 4);
    view.measure(0, std::numeric_limits<double>::infinity());
    view.measure(3, -2);
    view.measure(5, 42);
    check(view.top(4) == 19 && view.height() == 25);
}
void mutations() {
    nuski::richtext::BlockViewport view;
    std::vector<double> heights(8193, 0.5);
    view.reset(heights);
    std::mt19937 random(1212);
    for (int i = 0; i < 2000; ++i) {
        auto at = random() % heights.size();
        heights[at] = (random() % 100) * 0.25;
        view.measure(at, heights[at]);
        double y = random() % 25000;
        std::size_t index = 0;
        double sum = 0;
        while (index < heights.size() && sum + heights[index] <= y) sum += heights[index++];
        check(view.blockAt(y) == index);
        check(view.top(index) == sum);
    }
}
} // namespace
int main() {
    edges();
    mutations();
}

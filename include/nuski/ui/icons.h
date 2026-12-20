// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/image.h>

#include <string_view>

namespace nuski::ui::icons {

inline constexpr std::string_view search =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<circle cx='11' cy='11' r='7'/>"
    "<line x1='21' y1='21' x2='16.65' y2='16.65'/>"
    "</svg>";

inline constexpr std::string_view close =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<line x1='18' y1='6' x2='6' y2='18'/>"
    "<line x1='6' y1='6' x2='18' y2='18'/>"
    "</svg>";

inline constexpr std::string_view check =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M 20 6 L 9 17 L 4 12'/>"
    "</svg>";

inline constexpr std::string_view chevronRight =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M 9 18 L 15 12 L 9 6'/>"
    "</svg>";

inline constexpr std::string_view chevronDown =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M 6 9 L 12 15 L 18 9'/>"
    "</svg>";

inline constexpr std::string_view chevronUp =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M 18 15 L 12 9 L 6 15'/>"
    "</svg>";

inline constexpr std::string_view folder =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M 3 7 A 2 2 0 0 1 5 5 L 9 5 L 11 7 L 19 7 A 2 2 0 0 1 21 9 L 21 17 A 2 2 0 0 1 19 19 L 5 19 A 2 2 0 0 1 3 17 Z'/>"
    "</svg>";

inline constexpr std::string_view file =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M 14 2 L 6 2 A 2 2 0 0 0 4 4 L 4 20 A 2 2 0 0 0 6 22 L 18 22 A 2 2 0 0 0 20 20 L 20 8 Z'/>"
    "<path d='M 14 2 L 14 8 L 20 8'/>"
    "</svg>";

inline constexpr std::string_view plus =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<line x1='12' y1='5' x2='12' y2='19'/>"
    "<line x1='5' y1='12' x2='19' y2='12'/>"
    "</svg>";

inline constexpr std::string_view minus =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<line x1='5' y1='12' x2='19' y2='12'/>"
    "</svg>";

inline constexpr std::string_view settings =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<circle cx='12' cy='12' r='3'/>"
    "<circle cx='12' cy='12' r='7'/>"
    "<line x1='12' y1='2' x2='12' y2='5'/>"
    "<line x1='12' y1='19' x2='12' y2='22'/>"
    "<line x1='2' y1='12' x2='5' y2='12'/>"
    "<line x1='19' y1='12' x2='22' y2='12'/>"
    "<line x1='4.9' y1='4.9' x2='7.1' y2='7.1'/>"
    "<line x1='16.9' y1='16.9' x2='19.1' y2='19.1'/>"
    "<line x1='19.1' y1='4.9' x2='16.9' y2='7.1'/>"
    "<line x1='7.1' y1='16.9' x2='4.9' y2='19.1'/>"
    "</svg>";

inline constexpr std::string_view info =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<circle cx='12' cy='12' r='9'/>"
    "<line x1='12' y1='16' x2='12' y2='12'/>"
    "<circle cx='12' cy='8' r='1' fill='white' stroke='none'/>"
    "</svg>";

inline constexpr std::string_view warning =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M 12 3 L 21 19 L 3 19 Z'/>"
    "<line x1='12' y1='9' x2='12' y2='13'/>"
    "<circle cx='12' cy='16.5' r='1' fill='white' stroke='none'/>"
    "</svg>";

inline constexpr std::string_view error =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<circle cx='12' cy='12' r='9'/>"
    "<line x1='15' y1='9' x2='9' y2='15'/>"
    "<line x1='9' y1='9' x2='15' y2='15'/>"
    "</svg>";

inline constexpr std::string_view command =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M 18 3 A 3 3 0 0 0 15 6 L 15 18 A 3 3 0 0 0 18 21 A 3 3 0 0 0 21 18 A 3 3 0 0 0 18 15 L 6 15 A 3 3 0 0 0 3 18 A 3 3 0 0 0 6 21 A 3 3 0 0 0 9 18 L 9 6 A 3 3 0 0 0 6 3 A 3 3 0 0 0 3 6 A 3 3 0 0 0 6 9 L 18 9 A 3 3 0 0 0 21 6 A 3 3 0 0 0 18 3 Z'/>"
    "</svg>";

inline constexpr std::string_view menu =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<line x1='4' y1='6' x2='20' y2='6'/>"
    "<line x1='4' y1='12' x2='20' y2='12'/>"
    "<line x1='4' y1='18' x2='20' y2='18'/>"
    "</svg>";

inline constexpr std::string_view sortAsc =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<line x1='11' y1='5' x2='20' y2='5'/>"
    "<line x1='11' y1='10' x2='17' y2='10'/>"
    "<line x1='11' y1='15' x2='14' y2='15'/>"
    "<path d='M 4 11 L 7 8 L 10 11'/>"
    "<line x1='7' y1='8' x2='7' y2='19'/>"
    "</svg>";

inline constexpr std::string_view sortDesc =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<line x1='11' y1='5' x2='14' y2='5'/>"
    "<line x1='11' y1='10' x2='17' y2='10'/>"
    "<line x1='11' y1='15' x2='20' y2='15'/>"
    "<path d='M 4 16 L 7 19 L 10 16'/>"
    "<line x1='7' y1='5' x2='7' y2='19'/>"
    "</svg>";

inline constexpr std::string_view refresh =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M 21 12 A 9 9 0 1 1 18.36 5.64'/>"
    "<path d='M 21 3 L 21 8 L 16 8'/>"
    "</svg>";

inline constexpr std::string_view copy =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<rect x='9' y='9' width='11' height='11' rx='2'/>"
    "<path d='M 5 15 L 4 15 A 2 2 0 0 1 2 13 L 2 4 A 2 2 0 0 1 4 2 L 13 2 A 2 2 0 0 1 15 4 L 15 5'/>"
    "</svg>";

inline constexpr std::string_view trash =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<line x1='3' y1='6' x2='21' y2='6'/>"
    "<path d='M 8 6 L 8 4 A 2 2 0 0 1 10 2 L 14 2 A 2 2 0 0 1 16 4 L 16 6'/>"
    "<path d='M 5 6 L 6 20 A 2 2 0 0 0 8 22 L 16 22 A 2 2 0 0 0 18 20 L 19 6'/>"
    "<line x1='10' y1='11' x2='10' y2='17'/>"
    "<line x1='14' y1='11' x2='14' y2='17'/>"
    "</svg>";

inline constexpr std::string_view sun =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<circle cx='12' cy='12' r='4'/>"
    "<line x1='12' y1='2' x2='12' y2='4'/>"
    "<line x1='12' y1='20' x2='12' y2='22'/>"
    "<line x1='4.93' y1='4.93' x2='6.34' y2='6.34'/>"
    "<line x1='17.66' y1='17.66' x2='19.07' y2='19.07'/>"
    "<line x1='2' y1='12' x2='4' y2='12'/>"
    "<line x1='20' y1='12' x2='22' y2='12'/>"
    "<line x1='6.34' y1='17.66' x2='4.93' y2='19.07'/>"
    "<line x1='19.07' y1='4.93' x2='17.66' y2='6.34'/>"
    "</svg>";

inline constexpr std::string_view moon =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M 21 12.79 A 9 9 0 1 1 11.21 3 A 7 7 0 0 0 21 12.79 Z'/>"
    "</svg>";

inline constexpr std::string_view upload =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M 21 15 L 21 19 A 2 2 0 0 1 19 21 L 5 21 A 2 2 0 0 1 3 19 L 3 15'/>"
    "<path d='M 17 8 L 12 3 L 7 8'/>"
    "<line x1='12' y1='3' x2='12' y2='15'/>"
    "</svg>";

inline constexpr std::string_view download =
    "<svg viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M 21 15 L 21 19 A 2 2 0 0 1 19 21 L 5 21 A 2 2 0 0 1 3 19 L 3 15'/>"
    "<path d='M 7 10 L 12 15 L 17 10'/>"
    "<line x1='12' y1='15' x2='12' y2='3'/>"
    "</svg>";

inline gfx::MaskImage render(std::string_view svg, unsigned px) {
    return gfx::rasterizeSvgMask(svg, px, px).value_or(gfx::MaskImage{});
}

} // namespace nuski::ui::icons

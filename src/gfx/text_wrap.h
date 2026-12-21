// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/text_layout.h>

namespace nuski::gfx::detail {

// Same byte offsets as TextLayout::wrap, without building the final shaped
// runs. Editors shape their visible rows with selection and IME state later.
std::vector<size_t> wrappedLineStarts(std::string_view text, const FontCollection& fonts,
                                      double pxSize, double maxWidth, const TextShapeParams& params,
                                      double scale);

} // namespace nuski::gfx::detail

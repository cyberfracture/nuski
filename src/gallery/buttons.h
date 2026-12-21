// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/json.h>
#include <nuski/ui/kit.h>

namespace nuski::gallery {
void addButtonPage(ui::Widget& pages, ui::PageHeader& header, core::JsonValue::Array& catalog);
}

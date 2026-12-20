# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
file(READ "${SDF_COMMON}" sdf_body)
file(READ "${MSL_SOURCE}" msl_body)
string(REPLACE "#include \"../../include/nuski/gfx/sdf_common.h\"" "${sdf_body}" combined "${msl_body}")
file(WRITE "${OUT_HEADER}" "#pragma once\n#define NUSKI_METAL_USE_SOURCE 1\nstatic const char ui_sdf_msl_source[] = R\"NUSKI_MSL(${combined})NUSKI_MSL\";\n")

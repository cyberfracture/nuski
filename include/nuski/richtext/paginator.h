// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/richtext/layout.h>
#include <nuski/pdf/pdf_writer.h>

namespace nuski::richtext {

struct PageOptions {
    float width{612}, height{792};
    gfx::EdgeInsets margins{36, 36, 36, 36};
    // Register the same TrueType face in PdfDocument under this name.
    // Fallback faces append "-<face_id>", monospace adds "-mono" first.
    std::string fontName{"Nuski"};
};

class DocumentPaginator {
public:
    static std::vector<gfx::VectorRecording> paginate(const RichLayout&, const PageOptions& = {},
                                                       gfx::DocumentImageCache* images = nullptr);
    static void exportToPdf(pdf::PdfDocument&, const RichLayout&, const PageOptions& = {},
                            gfx::DocumentImageCache* images = nullptr);
};

} // namespace nuski::richtext

// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "../probe.h"

#include <QImage>
#include <QPainter>

namespace {
QColor rgba(std::uint32_t value) {
    return QColor(value & 255, (value >> 8) & 255, (value >> 16) & 255);
}

struct Surface {
    QImage image{probe::width, probe::height, QImage::Format_RGBA8888_Premultiplied};

    const unsigned char* draw(int count, int phase) {
        QPainter painter(&image);
        painter.fillRect(image.rect(), rgba(probe::clear));
        probe::scene(count, phase, [&](int x, int y, int w, int h, std::uint32_t color) {
            painter.fillRect(x, y, w, h, rgba(color));
        });
        painter.end();
        return image.constBits();
    }
};
} // namespace

int main() {
    return probe::run<Surface>(qVersion());
}

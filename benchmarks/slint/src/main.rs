// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
use slint::platform::software_renderer::{
    MinimalSoftwareWindow, PremultipliedRgbaColor as Pixel, RepaintBufferType,
};
use slint::platform::{Platform, PlatformError, WindowAdapter};
use slint::{ComponentHandle, PhysicalSize};
use std::{rc::Rc, time::Instant};

#[cfg(feature = "desktop")]
mod desktop;

struct Headless(Rc<MinimalSoftwareWindow>);

impl Platform for Headless {
    fn create_window_adapter(&self) -> Result<Rc<dyn WindowAdapter>, PlatformError> {
        Ok(self.0.clone())
    }
}

slint::slint! {
    #[edition = "1.19"]
    export component Scene inherits Window {
        width: 960px;
        height: 600px;
        background: rgb(15, 23, 33);
        in property <int> count;
        in property <int> phase;
        in property <bool> scrolling;
        title: "Slint | Desktop benchmark";
        private property <int> columns: count == 60 ? 10 : 40;
        private property <length> cell-w: count == 60 ? 96px : 24px;
        private property <length> cell-h: count == 60 ? 100px : 25px;
        for i in root.count : Rectangle {
            x: root.count == 320 ? i * 3px : mod(i, root.columns) * root.cell-w + 2px;
            y: root.count == 320 ? 600px - self.height :
                mod(floor(i / root.columns) * root.cell-h + 602px -
                    (root.scrolling ? root.phase * 3px : 0px), 600px);
            width: root.count == 320 ? 2px : root.cell-w - 4px;
            height: root.count == 320 ? 40px + mod(i * 37 + root.phase * 73, 540) * 1px :
                root.cell-h - 4px;
            background: mod(i + root.phase, 2) == 1 ? rgb(64, 237, 186) : rgb(95, 133, 255);
        }
    }
}

fn digest(buffer: &[Pixel]) -> u32 {
    buffer
        .iter()
        .flat_map(|p| [p.red, p.green, p.blue, p.alpha])
        .fold(2166136261, |hash, byte| {
            (hash ^ byte as u32).wrapping_mul(16777619)
        })
}

fn measure(scene: &Scene, window: &MinimalSoftwareWindow, count: i32) {
    scene.set_count(count);
    let mut buffer = vec![Pixel::default(); 960 * 600];
    let draw = |phase, buffer: &mut [Pixel]| {
        scene.set_phase(phase);
        window.request_redraw();
        assert!(window.draw_if_needed(|renderer| {
            renderer.render(buffer, 960);
        }));
        std::hint::black_box(buffer);
    };
    draw(0, &mut buffer);
    let first = digest(&buffer);
    draw(1, &mut buffer);
    let second = digest(&buffer);
    let mut samples = Vec::new();
    for n in -5..25 {
        let start = Instant::now();
        for frame in 0..16 {
            draw(frame % 2, &mut buffer);
        }
        if n >= 0 {
            samples.push(start.elapsed().as_secs_f64() * 1e6 / 16.);
        }
    }
    print!(r#"{{"pixels":[{first},{second}],"us":{samples:?}}}"#);
}

fn main() {
    if std::env::args().nth(1).as_deref() == Some("--desktop") {
        #[cfg(feature = "desktop")]
        return desktop::run();
        #[cfg(not(feature = "desktop"))]
        panic!("Rebuild the Slint probe with its desktop feature");
    }
    let window = MinimalSoftwareWindow::new(RepaintBufferType::NewBuffer);
    slint::platform::set_platform(Box::new(Headless(window.clone()))).unwrap();
    let scene = Scene::new().unwrap();
    scene.show().unwrap();
    window.set_size(PhysicalSize::new(960, 600));
    print!(r#"{{"version":"1.19.1""#);
    for (name, count) in [("tiles", 60), ("bars", 320), ("dense", 960)] {
        print!(r#","{name}":"#);
        measure(&scene, &window, count);
    }
    println!("}}");
}

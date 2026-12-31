// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
use super::Scene;
use slint::{ComponentHandle, GraphicsAPI, RenderingState};
use std::time::{Duration, Instant};

const COUNTS: [i32; 3] = [60, 320, 960];
const WARM: usize = 24;
const TOTAL: usize = WARM + 120;

pub fn run() {
    slint::BackendSelector::new()
        .backend_name("winit".into())
        .renderer_name("femtovg".into())
        .select()
        .unwrap();
    let ui = Scene::new().unwrap();
    ui.set_count(COUNTS[0]);
    let weak = ui.as_weak();
    let mut frame = 0;
    let mut last = Instant::now();
    let mut size = None;
    let mut samples = [Vec::new(), Vec::new(), Vec::new()];
    ui.window().set_rendering_notifier(move |state, api| {
        if !matches!(state, RenderingState::AfterRendering) || frame == TOTAL * 3 {
            return;
        }
        assert!(matches!(api, GraphicsAPI::NativeOpenGL { .. }));
        let now = Instant::now();
        let current = weak.upgrade().unwrap();
        let dims = current.window().size();
        assert_eq!(*size.get_or_insert(dims), dims);
        let index = frame / TOTAL;
        let phase = (frame % TOTAL) as i32;
        if current.get_count() != COUNTS[index] || current.get_phase() != phase {
            return;
        }
        if frame == 0 { println!("first"); }
        if frame % TOTAL >= WARM {
            samples[index].push((now - last).as_secs_f64() * 1e6);
        }
        last = now;
        frame += 1;
        if frame == 3 * TOTAL {
            println!("idle");
            println!(r#"{{"version":"1.19.1","backend":"OpenGL","size":[{},{}],"frames":{},"scenes":{{"tiles":{:?},"bars":{:?},"dense":{:?}}}}}"#,
                     dims.width, dims.height, frame, samples[0], samples[1], samples[2]);
            slint::Timer::single_shot(Duration::from_millis(1250), || slint::quit_event_loop().unwrap());
            return;
        }
        weak.upgrade_in_event_loop(move |next| {
            next.set_count(COUNTS[frame / TOTAL]);
            next.set_scrolling(frame / TOTAL == 2);
            next.set_phase((frame % TOTAL) as i32);
            next.window().request_redraw();
        }).unwrap();
    }).unwrap();
    ui.run().unwrap();
}

// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

#[tauri::command]
fn configure() -> bool {
    std::env::args().nth(1).as_deref() == Some("--desktop")
}

#[tauri::command]
fn marker(first: bool) {
    use std::io::Write;
    println!("{}", if first { "first" } else { "idle" });
    std::io::stdout().flush().unwrap();
}

#[tauri::command]
fn complete(app: tauri::AppHandle, result: String) {
    let engine = tauri::webview_version().unwrap_or_default();
    println!(
        r#"{{"version":"{}","webview":"{}","scenes":{}}}"#,
        tauri::VERSION,
        engine,
        result
    );
    app.exit(0);
}

fn main() {
    let mut context = tauri::generate_context!();
    if configure() {
        let window = &mut context.config_mut().app.windows[0];
        window.visible = true;
        window.resizable = false;
        window.decorations = false;
        window.title = "Tauri | Desktop benchmark".into();
    }
    tauri::Builder::default()
        .invoke_handler(tauri::generate_handler![configure, marker, complete])
        .run(context)
        .expect("WebView initialization failed");
}

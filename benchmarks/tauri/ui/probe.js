// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
const canvas = document.querySelector("canvas");
const invoke = window.__TAURI__.core.invoke;
let ctx;

function draw(count, phase, desktop = false) {
    ctx.fillStyle = "#0f1721";
    ctx.fillRect(0, 0, 960, 600);
    const columns = count === 60 ? 10 : 40;
    const w = 960 / columns, h = 600 / (count / columns);
    for (let i = 0; i < count; ++i) {
        ctx.fillStyle = (i + phase) % 2 ? "#40edba" : "#5f85ff";
        if (count === 320) {
            const bar = 40 + (i * 37 + phase * 73) % 540;
            ctx.fillRect(i * 3, 600 - bar, 2, bar);
        } else {
            let y = Math.floor(i / columns) * h + 2;
            if (desktop && count === 960) y = (y + 600 - phase * 3) % 600;
            ctx.fillRect(i % columns * w + 2, y, w - 4, h - 4);
        }
    }
    if (desktop) return;
    // Flush deferred work and produce the same CPU-readable output as the other probes.
    return ctx.getImageData(0, 0, 960, 600).data;
}

function digest(bytes) {
    let hash = 2166136261;
    for (let i = 0; i < bytes.length; ++i) hash = Math.imul(hash ^ bytes[i], 16777619);
    return hash >>> 0;
}

function measure(count) {
    const pixels = [digest(draw(count, 0)), digest(draw(count, 1))];
    const us = [];
    for (let n = -5; n < 25; ++n) {
        const start = performance.now();
        for (let frame = 0; frame < 16; ++frame) draw(count, frame % 2);
        if (n >= 0) us.push((performance.now() - start) * 1000 / 16);
    }
    return {pixels, us};
}

function interactive() {
    const scale = window.devicePixelRatio;
    canvas.width = Math.round(960 * scale);
    canvas.height = Math.round(600 * scale);
    ctx = canvas.getContext("2d");
    ctx.scale(scale, scale);
    const result = {backend: "Canvas2D", size: [canvas.width, canvas.height],
        frames: 0, scenes: {tiles: [], bars: [], dense: []}};
    const keys = ["tiles", "bars", "dense"];
    let last;
    function next() {
        if (document.hidden || innerWidth !== 960 || innerHeight !== 600 || scale !== devicePixelRatio) {
            if (!result.frames && performance.now() < 3000) return requestAnimationFrame(next);
            const error = {hidden: document.hidden, innerWidth, innerHeight, scale, devicePixelRatio};
            return invoke("complete", {result: JSON.stringify({error})});
        }
        const index = Math.floor(result.frames / 144);
        const phase = result.frames % 144;
        draw([60, 320, 960][index], phase, true);
        const now = performance.now();
        if (result.frames === 0) invoke("marker", {first: true});
        if (phase >= 24) result.scenes[keys[index]].push((now - last) * 1000);
        last = now;
        if (++result.frames < 432) return requestAnimationFrame(next);
        invoke("marker", {first: false});
        setTimeout(() => invoke("complete", {result: JSON.stringify(result)}), 1250);
    }
    requestAnimationFrame(next);
}

invoke("configure").then(desktop => {
    if (desktop) return interactive();
    ctx = canvas.getContext("2d", {willReadFrequently: true});
    const scenes = {tiles: measure(60), bars: measure(320), dense: measure(960)};
    return invoke("complete", {result: JSON.stringify(scenes)});
});

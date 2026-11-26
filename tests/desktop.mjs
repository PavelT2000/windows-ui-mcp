import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import { mkdtemp, readFile, rmdir, unlink, writeFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import os from 'node:os';
import path from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';

const build = path.resolve(process.argv[2] ?? 'build');
const require = createRequire(path.join(build, 'mcp-client', 'package.json'));
const { Client } = require('@modelcontextprotocol/sdk/client/index.js');
const { StdioClientTransport } = require('@modelcontextprotocol/sdk/client/stdio.js');
const { PNG } = require('pngjs');

const client = new Client({ name: 'windows-mcp-desktop-test', version: '1.0.0' });
const transport = new StdioClientTransport({ command: path.join(build, 'windows-ui-mcp.exe') });
const call = (name, args = {}) => client.callTool({ name, arguments: args });

function ok(result) {
    assert.equal(result.isError, false, JSON.stringify(result.structuredContent));
    return result.structuredContent;
}

function rejected(result, expression) {
    assert.equal(result.isError, true);
    assert.match(result.structuredContent.message, expression);
}

async function checkRename() {
    const folder = await mkdtemp(path.join(os.tmpdir(), 'mcp-rename-'));
    const source = path.join(folder, 'черновик.txt');
    const used = path.join(folder, 'занято.txt');
    const target = path.join(folder, 'готово.txt');
    try {
        await writeFile(source, 'original');
        await writeFile(used, 'existing');
        rejected(await call('rename_file', { path: source, new_name: 'занято.txt' }), /Rename file failed/);
        rejected(await call('rename_file', { path: source, new_name: '../наружу.txt' }), /valid Windows file name/);
        rejected(await call('rename_file', { path: source, new_name: 'cOn.txt' }), /valid Windows file name/);
        rejected(await call('rename_file', { path: folder, new_name: 'папка' }), /regular file/);
        assert.equal(await readFile(source, 'utf8'), 'original');
        assert.equal(await readFile(used, 'utf8'), 'existing');
        const result = await call('rename_file', { path: source, new_name: 'готово.txt' });
        assert.deepEqual(ok(result), { performed: true, path: target });
        assert.deepEqual(result.content.map((item) => item.type), ['text']);
        assert.equal(await readFile(target, 'utf8'), 'original');
        await assert.rejects(readFile(source), { code: 'ENOENT' });
        console.log('Direct Unicode rename OK, one text response, no overwrite');
    } finally {
        for (const file of [source, used, target]) {
            await unlink(file).catch((error) => { if (error.code !== 'ENOENT') throw error; });
        }
        await rmdir(folder);
    }
}

async function waitForWindow(pid) {
    const deadline = Date.now() + 6000;
    let last;
    while (Date.now() < deadline) {
        last = (await call('snapshot', { include_image: false })).structuredContent;
        if (last.window_pid === pid) return last;
        await delay(100);
    }
    assert.fail('Expected foreground process ' + pid + ', received ' + (last?.window_pid ?? 'none'));
}

function moveFixture(pid, x, y) {
    const script = [
        "$ProgressPreference = 'SilentlyContinue'",
        "Add-Type -Namespace Test -Name Window -MemberDefinition @'",
        '[DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr w, IntPtr insertAfter, int x, int y, int cx, int cy, uint flags);',
        '[DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr w, out Rect rect);',
        '[DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr w, ref Point point);',
        '[DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);',
        '[StructLayout(LayoutKind.Sequential)] public struct Rect { public int left, top, right, bottom; }',
        '[StructLayout(LayoutKind.Sequential)] public struct Point { public int x, y; }',
        "'@",
        '$process = Get-Process -Id ' + pid,
        'for ($i = 0; $i -lt 60 -and !$process.MainWindowHandle; $i++) { Start-Sleep -Milliseconds 100; $process.Refresh() }',
        '$handle = $process.MainWindowHandle',
        '[void][Test.Window]::SetThreadDpiAwarenessContext([IntPtr](-4))',
        'if (!$handle -or ![Test.Window]::SetWindowPos($handle, [IntPtr](-1), ' + x + ', ' + y + ', 0, 0, 0x11)) { exit 1 }',
        '$rect = New-Object Test.Window+Rect',
        '$point = New-Object Test.Window+Point',
        'if (![Test.Window]::GetClientRect($handle, [ref]$rect) -or ![Test.Window]::ClientToScreen($handle, [ref]$point)) { exit 1 }',
        '@{ x = $point.x; y = $point.y; width = $rect.right; height = $rect.bottom } | ConvertTo-Json -Compress',
    ].join('\n');
    const encoded = Buffer.from(script, 'utf16le').toString('base64');
    return JSON.parse(execFileSync('powershell.exe', ['-NoProfile', '-EncodedCommand', encoded],
        { encoding: 'utf8', windowsHide: true }));
}

function imagePixel(position, origin, frameSize, imageSize) {
    return Math.floor((position - origin) * imageSize / frameSize);
}

function screenPixel(pixel, origin, frameSize, imageSize) {
    return origin + Math.floor((pixel + 0.5) * frameSize / imageSize);
}

async function aimAtFixture(monitor, window) {
    const photo = await call('snapshot_desktop', { monitor: monitor.monitor });
    const desktop = ok(photo);
    const image = PNG.sync.read(Buffer.from(photo.content.find((item) => item.type === 'image').data, 'base64'));
    assert.deepEqual({ width: image.width, height: image.height }, desktop.image_size);
    assert.equal(Math.max(image.width, image.height), Math.min(1600, Math.max(desktop.frame.width, desktop.frame.height)));
    rejected(await call('type_text', { snapshot_id: desktop.snapshot_id, text: 'unexpected' }), /active window/);
    const x = imagePixel(window.x + Math.floor(window.width * .08), desktop.frame.x, desktop.frame.width, image.width);
    const y = imagePixel(window.y + Math.floor(window.height * .65), desktop.frame.y, desktop.frame.height, image.height);
    assert.ok(x >= 0 && x < image.width && y >= 0 && y < image.height);
    const pixel = (y * image.width + x) * 4;
    assert.deepEqual(Array.from(image.data.subarray(pixel, pixel + 3)), [17, 98, 143], 'Test canvas is visible under the chosen point');
    return { args: { snapshot_id: desktop.snapshot_id, x, y }, point: {
        x: screenPixel(x, desktop.frame.x, desktop.frame.width, image.width),
        y: screenPixel(y, desktop.frame.y, desktop.frame.height, image.height),
    }};
}

async function focusThroughAnotherSession(monitor, window, pid) {
    const other = new Client({ name: 'windows-mcp-focus-fixture', version: '1.0.0' });
    const invoke = (name, args) => other.callTool({ name, arguments: args });
    try {
        await other.connect(new StdioClientTransport({ command: path.join(build, 'windows-ui-mcp.exe') }));
        const frame = ok(await invoke('snapshot_desktop', { monitor: monitor.monitor }));
        const x = imagePixel(window.x + 100, frame.frame.x, frame.frame.width, frame.image_size.width);
        const y = imagePixel(window.y - 15, frame.frame.y, frame.frame.height, frame.image_size.height);
        ok(await invoke('click', { snapshot_id: frame.snapshot_id, x, y }));
        for (let attempt = 0; attempt < 20; ++attempt) {
            const active = await invoke('snapshot', { include_image: false });
            if (active.structuredContent?.window_pid === pid) return;
            await delay(120);
        }
        assert.fail('The other client did not activate the test window');
    } finally {
        await other.close();
    }
}

async function checkOverlay(monitors, point) {
    const script = await readFile(new URL('probe-overlay.ps1', import.meta.url), 'utf8');
    const encoded = Buffer.from("$ProgressPreference = 'SilentlyContinue'\n" + script, 'utf16le').toString('base64');
    const probe = () => JSON.parse(execFileSync('powershell.exe', ['-NoProfile', '-EncodedCommand', encoded],
        { encoding: 'utf8', windowsHide: true, env: { ...process.env, WINDOWS_MCP_TEST_PROCESS: String(transport.pid) } }));
    const visuals = probe();
    const borders = visuals.filter((v) => v.kind === 'WindowsMcpActivityBorder');
    assert.equal(borders.length, monitors.length);
    for (const { frame } of monitors) {
        assert.ok(borders.some((v) => v.visible && v.x === frame.x && v.y === frame.y &&
            v.width === frame.width && v.height === frame.height), 'Border covers the monitor perimeter');
    }
    const pointer = visuals.find((v) => v.kind === 'WindowsMcpActivityPointer');
    assert.ok(pointer?.visible, 'Pointer is visible after the click');
    assert.equal(pointer.x + 22, point.x);
    assert.equal(pointer.y + 20, point.y);
    for (const v of visuals) assert.equal(v.style & 0x08080020, 0x08080020, 'Overlay is layered and click-through without focus');
    const photo = await call('snapshot_desktop', { monitor: monitors.find(({ frame }) =>
        point.x >= frame.x && point.x < frame.x + frame.width &&
        point.y >= frame.y && point.y < frame.y + frame.height).monitor });
    const snapshot = ok(photo);
    const image = PNG.sync.read(Buffer.from(photo.content.find((item) => item.type === 'image').data, 'base64'));
    const tipX = imagePixel(point.x + 3, snapshot.frame.x, snapshot.frame.width, image.width);
    const tipY = imagePixel(point.y + 7, snapshot.frame.y, snapshot.frame.height, image.height);
    const tip = (tipY * image.width + tipX) * 4;
    assert.deepEqual(Array.from(image.data.subarray(tip, tip + 3)), [22, 113, 82], 'Pointer is excluded from the PNG');
    let borderPixels = 0;
    for (let x = 4; x < image.width - 4; x += 1) {
        const offset = (image.width + x) * 4;
        const ratio = x / image.width;
        const color = [216 * (1 - ratio), 255 - 26 * ratio, 42 + 213 * ratio];
        if (color.every((channel, i) => Math.abs(image.data[offset + i] - channel) < 8)) borderPixels += 1;
    }
    assert.ok(borderPixels < image.width / 2, 'Border is excluded from the PNG');
    await delay(4200);
    const afterPointer = probe();
    assert.ok(afterPointer.some((v) => v.kind === 'WindowsMcpActivityBorder' && v.visible), 'Border persists between tool calls');
    assert.ok(afterPointer.every((v) => v.kind !== 'WindowsMcpActivityPointer' || !v.visible), 'Pointer expires independently');
    const finished = ok(await call('finish_session'));
    assert.deepEqual(finished, { finished: true });
    assert.ok(probe().every((v) => !v.visible), 'finish_session hides the border immediately');
    console.log('Gradient border and pointer OK, hidden from PNG, finish_session hides immediately');
    if (process.env.WINDOWS_MCP_CHECK_BORDER_TIMEOUT === '1') {
        ok(await call('snapshot_desktop', { include_image: false }));
        assert.ok(probe().some((v) => v.kind === 'WindowsMcpActivityBorder' && v.visible), 'Border reappears on next tool call');
        await delay(21_000);
        assert.ok(probe().every((v) => !v.visible), 'Border disappears after 20 seconds idle');
        console.log('20-second border timeout OK');
    }
}

async function checkDesktop() {
    const meta = ok(await call('snapshot_desktop', { include_image: false }));
    assert.equal(meta.scope, 'desktop');
    assert.ok(meta.monitors.length > 0);
    rejected(await call('click', { snapshot_id: meta.snapshot_id, x: 0, y: 0 }), /image snapshot/);
    rejected(await call('snapshot_desktop', { monitor: 0 }), /positive ID/);
    rejected(await call('snapshot_desktop', { monitor: meta.monitors.length + 1 }), /Unknown monitor/);

    const windows = [];
    try {
        const monitor = meta.monitors.reduce((a, b) => a.frame.width >= b.frame.width ? a : b);
        const first = spawn(path.join(build, 'mcp-demo.exe'), { stdio: 'ignore' });
        windows.push(first);
        const firstFrame = moveFixture(first.pid, monitor.frame.x + 18, monitor.frame.y + 55);
        const second = spawn(path.join(build, 'mcp-demo.exe'), { stdio: 'ignore' });
        windows.push(second);
        const secondFrame = moveFixture(second.pid, monitor.frame.x + Math.floor(monitor.frame.width * .52),
            monitor.frame.y + 55);
        ok(await call('click', (await aimAtFixture(monitor, secondFrame)).args));
        await waitForWindow(second.pid);
        const aimed = await aimAtFixture(monitor, firstFrame);
        await focusThroughAnotherSession(monitor, firstFrame, first.pid);
        ok(await call('click', aimed.args));
        rejected(await call('click', aimed.args), /Stale/);
        const activated = await waitForWindow(first.pid);
        assert.ok(activated.elements.some((element) => element.name === 'Кликов по полотну: 1'));
        console.log('Scaled desktop PNG and click after a foreground change OK');
        await checkOverlay(meta.monitors, aimed.point);
    } finally {
        for (const window of windows) window.kill();
    }
}

try {
    await client.connect(transport);
    const tools = (await client.listTools()).tools;
    assert.ok(tools.some((tool) => tool.name === 'snapshot_desktop'));
    assert.ok(tools.some((tool) => tool.name === 'rename_file'));
    assert.ok(tools.some((tool) => tool.name === 'finish_session'));
    assert.ok(tools.find((tool) => tool.name === 'press_key').inputSchema.properties.key.enum.includes('Win'));
    await checkRename();
    await checkDesktop();
} finally {
    await client.close();
}

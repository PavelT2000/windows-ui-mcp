import assert from 'node:assert/strict';
import { writeFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import path from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';

const build = path.resolve(process.argv[2] ?? 'build');
const require = createRequire(path.join(build, 'mcp-client', 'package.json'));
const { Client } = require('@modelcontextprotocol/sdk/client/index.js');
const { StdioClientTransport } = require('@modelcontextprotocol/sdk/client/stdio.js');
const { PNG } = require('pngjs');

const client = new Client({ name: 'windows-ui-smoke', version: '1.0.0' });
const transport = new StdioClientTransport({
    command: path.join(build, 'windows-ui-mcp.exe'),
    args: ['--demo'],
    stderr: 'inherit',
});

const call = (name, args = {}) => client.callTool({ name, arguments: args });

function ok(result) {
    assert.equal(result.isError, false, JSON.stringify(result.structuredContent));
    return result.structuredContent;
}

function rejected(result, message) {
    assert.equal(result.isError, true, 'Tool should reject the request');
    assert.match(result.structuredContent.message, message);
}

async function snapshot(includeImage = false) {
    const result = await call('snapshot', { include_image: includeImage });
    const data = ok(result);
    const image = result.content.find((item) => item.type === 'image');
    assert.equal(data.image_included, includeImage);
    if (includeImage) assert.equal(image?.mimeType, 'image/png');
    else assert.equal(image, undefined);
    return { ...data, image: image && Buffer.from(image.data, 'base64') };
}

async function waitForText(expected, includeImage = false, matches = () => true) {
    const deadline = Date.now() + 5000;
    let last = [];
    while (Date.now() < deadline) {
        const current = await snapshot(includeImage);
        last = current.elements.map((element) => element.name);
        if (last.includes(expected) && await matches(current)) return current;
        await delay(100);
    }
    assert.fail('Window did not reach expected text and image state: ' +
        expected + ', last text ' + JSON.stringify(last));
}

function locatePad(image) {
    let left = image.width;
    let top = image.height;
    let right = -1;
    let bottom = -1;
    for (let y = 0; y < image.height; y += 1) {
        for (let x = 0; x < image.width; x += 1) {
            const i = (y * image.width + x) * 4;
            if (image.data[i] !== 17 || image.data[i + 1] !== 98 || image.data[i + 2] !== 143) continue;
            left = Math.min(left, x);
            top = Math.min(top, y);
            right = Math.max(right, x);
            bottom = Math.max(bottom, y);
        }
    }
    assert.ok(right - left > 30 && bottom - top > 20, 'Blue canvas is visible in the PNG');
    return { x: Math.floor((left + right) / 2), y: top + Math.floor((bottom - top) / 4) };
}

try {
    await client.connect(transport);
    const { tools } = await client.listTools();
    assert.deepEqual(tools.map((tool) => tool.name), [
        'snapshot', 'click', 'type_text', 'press_key', 'open_demo_window',
    ]);
    const beforeOpen = await call('snapshot', { include_image: false });
    rejected(beforeOpen, /Call open_demo_window/);
    const opened = ok(await call('open_demo_window'));
    console.log('MCP connection and tools/list OK');

    const initial = await snapshot();
    assert.equal(initial.window_pid, opened.demo_pid);
    assert.equal(initial.window_title, 'MCP — тестовое окно');
    assert.equal(initial.elements_available, true);
    assert.ok(initial.elements.some((element) => element.type === 'edit' && element.focused));
    rejected(await call('snapshot', { include_png: true }), /Unexpected argument/);
    rejected(await call('click', { snapshot_id: initial.snapshot_id, x: 0, y: 0 }), /image snapshot/);

    const message = 'Привет, MCP!';
    const typed = ok(await call('type_text', { snapshot_id: initial.snapshot_id, text: message + 'X' }));
    assert.equal(typed.utf16_units, message.length + 1);
    rejected(await call('press_key', { snapshot_id: initial.snapshot_id, key: 'Backspace' }), /Stale/);
    const afterTyping = await snapshot();
    ok(await call('press_key', { snapshot_id: afterTyping.snapshot_id, key: 'Backspace' }));

    const buttonFrame = await snapshot();
    const button = buttonFrame.elements.find((element) => element.name === 'Применить');
    assert.ok(button?.can_invoke, JSON.stringify(buttonFrame.elements));
    const invoked = ok(await call('click', { snapshot_id: buttonFrame.snapshot_id, element_id: button.id }));
    assert.equal(invoked.mode, 'uia_invoke');
    const beforePad = await waitForText('Применено: ' + message, true);
    console.log('Unicode, Backspace and UI Automation button OK');

    const image = PNG.sync.read(beforePad.image);
    assert.equal(image.width, beforePad.frame.width);
    assert.equal(image.height, beforePad.frame.height);
    await writeFile(path.join(build, 'demo-before.png'), beforePad.image);
    rejected(await call('click', { snapshot_id: beforePad.snapshot_id, x: image.width, y: 0 }), /outside/);

    const point = locatePad(image);
    const clicked = ok(await call('click', { snapshot_id: beforePad.snapshot_id, ...point }));
    assert.equal(clicked.mode, 'coordinates');
    await waitForText('Кликов по полотну: 1', true, async (current) => {
        await writeFile(path.join(build, 'demo-after.png'), current.image);
        const newImage = PNG.sync.read(current.image);
        // Проверяем заливку, поскольку курсор или системная подсказка могут закрыть точку клика.
        let greenPixels = 0;
        for (let i = 0; i < newImage.data.length; i += 4) {
            if (newImage.data[i] === 22 && newImage.data[i + 1] === 113 &&
                newImage.data[i + 2] === 82) greenPixels += 1;
        }
        return greenPixels > 1_000;
    });
    console.log('PNG and coordinate click OK at (' + point.x + ', ' + point.y + ')');
} finally {
    await client.close();
}

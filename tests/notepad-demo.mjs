import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import path from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';

const build = path.resolve(process.argv[2] ?? 'build');
const require = createRequire(path.join(build, 'mcp-client', 'package.json'));
const { Client } = require('@modelcontextprotocol/sdk/client/index.js');
const { StdioClientTransport } = require('@modelcontextprotocol/sdk/client/stdio.js');

const client = new Client({ name: 'notepad-mcp-demo', version: '1.0.0' });
const transport = new StdioClientTransport({
    command: path.join(build, 'windows-ui-mcp.exe'),
    args: ['--notepad-demo'],
    stderr: 'inherit',
});

async function call(name, args = {}) {
    const reply = await client.callTool({ name, arguments: args });
    assert.equal(reply.isError, false, name + ': ' + JSON.stringify(reply.structuredContent));
    return reply;
}

async function key(key) {
    const { structuredContent } = await call('snapshot', { include_image: false });
    await call('press_key', { snapshot_id: structuredContent.snapshot_id, key });
    console.log('MCP press_key ' + key);
}

async function type(text) {
    const { structuredContent } = await call('snapshot', { include_image: false });
    await call('type_text', { snapshot_id: structuredContent.snapshot_id, text });
    console.log('MCP type_text ' + text);
}

try {
    await client.connect(transport);
    const { tools } = await client.listTools();
    assert.ok(tools.some((tool) => tool.name === 'open_notepad_demo'));
    assert.ok(tools.some((tool) => tool.name === 'rename_and_run_demo'));
    const prematureRun = await client.callTool({ name: 'rename_and_run_demo', arguments: {} });
    assert.equal(prematureRun.isError, true);
    assert.match(prematureRun.structuredContent.message, /Save and close/);
    const opened = (await call('open_notepad_demo')).structuredContent;
    console.log('MCP open_notepad_demo ' + opened.file_path);

    const first = await call('snapshot', { include_image: true });
    assert.equal(first.structuredContent.window_pid, opened.notepad_pid);
    assert.ok(first.content.some((item) => item.type === 'image' && item.mimeType === 'image/png'));
    console.log('MCP snapshot PNG OK');

    await type('@echo off');
    await key('Enter');
    await type('echo MCP Notepad demo OK');
    await key('Ctrl+S');
    await delay(500);
    await key('Ctrl+W');

    const done = (await call('rename_and_run_demo')).structuredContent;
    assert.ok(done.batch_path.endsWith('.bat'));
    assert.equal(done.exit_code, 0);
    assert.equal(done.stdout.trim(), 'MCP Notepad demo OK');
    const repeatRun = await client.callTool({ name: 'rename_and_run_demo', arguments: {} });
    assert.equal(repeatRun.isError, true);
    console.log('MCP rename_and_run_demo ' + done.batch_path);
    console.log('Exit ' + done.exit_code + ', stdout: ' + done.stdout.trim());
} finally {
    await client.close();
}

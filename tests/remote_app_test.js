'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const vm = require('node:vm');

const assets = path.join(__dirname, '../resources/remote');
const code = fs.readFileSync(path.join(assets, 'app.js'), 'utf8');
const html = fs.readFileSync(path.join(assets, 'index.html'), 'utf8');
const storageKey = 'nx-remote-code';
const oldCode = '1'.repeat(32);
const newCode = '2'.repeat(32);
const track = {id: 'one', title: 'Track one'};
const labels = {play: 'Play', pause: 'Pause'};

function remote() {
    const elements = new Map();
    const actions = [];
    for (const [, id, attributes] of html.matchAll(/\bid="([^"]+)"([^>]*)>/g)) {
        const events = new Map();
        const action = attributes.match(/data-action="([^"]+)"/)?.[1];
        const element = {
            hidden: /\bhidden\b/.test(attributes),
            dataset: {action},
            addEventListener: (name, listener) => events.set(name, listener),
            emit: name => events.get(name)({preventDefault() {}}),
            replaceChildren() {},
        };
        elements.set(id, element);
        if (action) actions.push(element);
    }
    const stored = new Map([[storageKey, oldCode]]);
    const requests = [];
    let poll;
    const ready = vm.runInNewContext(code, {
        AbortController,
        document: {
            getElementById: id => elements.get(id),
            querySelectorAll: () => actions,
        },
        localStorage: {
            getItem: key => stored.get(key),
            setItem: (key, value) => stored.set(key, value),
            removeItem: key => stored.delete(key),
        },
        navigator: {language: 'en-US'},
        location: {hash: ''},
        setInterval: callback => { poll = callback; },
        // Keep requests controllable even after abort to simulate already settled fetches.
        fetch: (path, options) => new Promise(resolve => requests.push({
            path,
            options,
            respond: (state, status = 200) => resolve({
                status, ok: status < 300, json: () => state,
            }),
        })),
    });
    return {elements, stored, requests, poll, ready};
}

test('Disconnect survives a pending status response', async () => {
    const {elements, stored, requests, poll, ready} = remote();
    requests.shift().respond({current: track});
    await ready;
    assert.equal(elements.get('remote').hidden, false);

    const pending = poll();
    const request = requests.shift();
    elements.get('disconnect').emit('click');
    assert.equal(request.options.signal.aborted, true);
    request.respond({current: track});
    await pending;

    assert.equal(elements.get('remote').hidden, true);
    assert.equal(elements.get('pair').hidden, false);
    assert.equal(stored.has(storageKey), false);
});

test('An old unauthorized response leaves a new pairing connected', async () => {
    const {elements, stored, requests, poll, ready} = remote();
    requests.shift().respond({current: track});
    await ready;
    const pending = poll();
    const oldRequest = requests.shift();
    elements.get('disconnect').emit('click');
    elements.get('code').value = newCode;

    const paired = elements.get('pair').emit('submit');
    const newRequest = requests.shift();
    assert.equal(newRequest.options.headers.Authorization, `Bearer ${newCode}`);
    newRequest.respond({current: track});
    await paired;
    oldRequest.respond({}, 401);
    await pending;

    assert.equal(stored.get(storageKey), newCode);
    assert.equal(elements.get('remote').hidden, false);
    assert.equal(elements.get('pair').hidden, true);
});

test('Play is available with a stopped queue and disabled with an empty queue', async () => {
    const {elements, requests, poll, ready} = remote();
    const toggle = elements.get('toggle');
    requests.shift().respond({labels});
    await ready;
    assert.equal(toggle.textContent, 'Play');
    assert.equal(toggle.disabled, true);

    const stopped = poll();
    requests.shift().respond({labels, current: track, playing: false});
    await stopped;
    assert.equal(toggle.textContent, 'Play');
    assert.equal(toggle.disabled, false);
    const command = toggle.emit('click');
    const request = requests.shift();
    assert.equal(request.path, '/api/command');
    assert.deepEqual(JSON.parse(request.options.body), {action: 'toggle'});
    request.respond({});
    await command;

    const playing = poll();
    requests.shift().respond({labels, current: track, playing: true});
    await playing;
    assert.equal(toggle.textContent, 'Pause');
    assert.equal(toggle.disabled, false);
});

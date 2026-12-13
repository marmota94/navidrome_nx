'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const vm = require('node:vm');

const assets = path.join(__dirname, '../resources/remote');
const script = fs.readFileSync(path.join(assets, 'app.js'), 'utf8');
const html = fs.readFileSync(path.join(assets, 'index.html'), 'utf8');
const pairingKey = 'nx-remote-code';
const oldCode = '1'.repeat(32);
const newCode = '2'.repeat(32);
const track = {id:'one', kind:'song', title:'Track one', artist:'Artist one', duration:180};
const second = {id:'two', kind:'song', title:'Track two', artist:'Artist one', duration:190};
const album = {id:'album-one', kind:'album', title:'Album one', artist:'Artist one'};
const artist = {id:'artist-one', kind:'artist', title:'Artist one'};
const home = {recent:[album], newest:[]};
const flush = () => new Promise(resolve => setImmediate(resolve));

function remote({language = 'en-US', hash = '', savedCode = oldCode, wide = false} = {}) {
    const elements = new Map();
    const stored = new Map(savedCode ? [[pairingKey, savedCode]] : []);
    const requests = [];
    let poll;
    let activeElement;
    let elementUnderPointer;
    function element(tag = '') {
        const listeners = new Map();
        const attributes = new Map();
        const node = {
            tag,
            children: [],
            dataset: {},
            style: {},
            className: '',
            clientWidth: 320,
            clientHeight: 200,
            offsetHeight: 30,
            scrollTop: 0,
            top: 0,
            textContent: '',
            value: '',
            addEventListener(name, listener) { listeners.set(name, listener); },
            emit(name, fields = {}) {
                const event = {
                    target: node,
                    defaultPrevented: false,
                    preventDefault() { this.defaultPrevented = true; },
                    stopImmediatePropagation() {},
                    ...fields
                };
                listeners.get(name)?.(event);
                return event;
            },
            setAttribute(name, value) { attributes.set(name, String(value)); },
            getAttribute(name) { return attributes.get(name) ?? null; },
            removeAttribute(name) { attributes.delete(name); },
            toggleAttribute(name, value) {
                if (value) attributes.set(name, '');
                else attributes.delete(name);
            },
            append(...children) {
                children.forEach(child => { child.parent = node; });
                node.children.push(...children);
            },
            replaceChildren(...children) {
                node.children.forEach(child => { child.parent = undefined; });
                node.children = [];
                node.append(...children);
            },
            closest(selector) {
                if (selector === '.track-actions' && node.className.split(' ').includes('track-actions')) return node;
                if (selector === '[data-queue-index]' && node.dataset.queueIndex !== undefined) return node;
                if (selector === 'dialog:not([open])' && node.tag === 'dialog' && !node.open) return node;
                return node.parent?.closest(selector) || null;
            },
            showModal() { node.open = true; },
            close() { node.open = false; },
            focus() { activeElement = node; },
            setPointerCapture() {},
            getBoundingClientRect() { return {top:node.top, height:30}; }
        };
        node.classList = {
            add(name) { node.className = (node.className + ' ' + name).trim(); },
            remove(name) { node.className = node.className.split(' ').filter(value => value !== name).join(' '); }
        };
        return node;
    }
    for (const [, tag, id, attributes, label] of html.matchAll(/<(\w+)[^<>]*?\bid="([^"]+)"([^<>]*)>([^<>]*)/g)) {
        const node = Object.assign(element(tag), {hidden:/\bhidden\b/.test(attributes), textContent:label.trim()});
        for (const [, name, value] of attributes.matchAll(/([\w-]+)="([^"]*)"/g)) node.setAttribute(name, value);
        elements.set(id, node);
    }
    const document = Object.assign(element(), {
        documentElement: {},
        getElementById: id => elements.get(id),
        querySelectorAll: () => [...elements.values()],
        querySelector: () => [...elements.values()].find(node => node.tag === 'dialog' && node.open),
        elementFromPoint: () => elementUnderPointer,
        createElement: element
    });
    Object.defineProperty(document, 'activeElement', {get: () => activeElement});
    const window = Object.assign(element(), {
        scrollY: 0,
        scrollTo(_, top) { this.scrollY = top; },
        matchMedia: () => Object.assign(element(), {matches:wide})
    });
    const replacedPaths = [];
    vm.runInNewContext(script, {
        AbortController,
        window,
        document,
        localStorage: {
            getItem: key => stored.get(key),
            setItem: (key, value) => stored.set(key, value),
            removeItem: key => stored.delete(key)
        },
        navigator: {language},
        location: {hash, pathname:'/'},
        history: {replaceState: (_, __, pathname) => replacedPaths.push(pathname)},
        setInterval: callback => { poll = callback; },
        setTimeout() {},
        clearTimeout() {},
        // Leave fetches under test control even after abort to exercise late responses.
        fetch: (requestPath, options) => new Promise((resolve, reject) => requests.push({
            path:requestPath,
            options,
            body: options.body && JSON.parse(options.body),
            fail: reject,
            respond: (state, status = 200) => resolve({status, ok: status < 300, json: () => state})
        }))
    });
    const get = id => elements.get(id);
    const take = requestPath => {
        assert.equal(requests[0]?.path, requestPath);
        return requests.shift();
    };
    async function respond(requestPath, state, status) {
        take(requestPath).respond(state, status);
        await flush();
    }
    async function state(state) {
        if (!requests.length) poll();
        await respond('/api/state', {home, ...state});
    }
    async function acknowledge(action, fields, state, result) {
        const command = take('/api/command');
        const {receipt, ...commandFields} = command.body;
        assert.ok(receipt);
        assert.deepEqual(commandFields, {action, ...fields});
        command.respond({accepted:true});
        await flush();
        await respond('/api/state', {home, ...state, receipts:{[receipt]:''}});
        if (result) await respond('/api/result/' + receipt, result);
    }
    return {get, take, respond, state, acknowledge, requests, poll: () => poll(), stored, window, document, replacedPaths,
        pointerOver: value => { elementUnderPointer = value; }};
}

function menuAction(app, label) {
    const node = app.get('menu-actions').children.find(child => child.textContent === label);
    assert.ok(node, 'Missing menu action ' + label);
    node.emit('click');
}

function disconnect(app) {
    app.get('device').emit('click');
    menuAction(app, 'Disconnect');
}

async function search(app, results = {songs:[track]}) {
    app.get('search-tab').emit('click');
    app.get('query').value = 'Track';
    app.get('search').emit('submit');
    await app.acknowledge('search', {query:'Track', type:'all'}, {}, results);
}

function searchRow(app, section = 0) {
    return app.get('search-results').children[section].children[1].children[0];
}

test('Disconnect survives a pending status response', async () => {
    const app = remote();
    await app.state({current:track});
    assert.equal(app.get('remote').hidden, false);
    const pending = app.poll();
    const request = app.take('/api/state');
    disconnect(app);
    assert.equal(request.options.signal.aborted, true);
    request.respond({current:track});
    await pending;
    assert.equal(app.get('remote').hidden, true);
    assert.equal(app.get('pair').hidden, false);
    assert.equal(app.stored.has(pairingKey), false);
});

test('An old unauthorized response leaves a new pairing connected', async () => {
    const app = remote();
    await app.state({current:track});
    const pending = app.poll();
    const oldRequest = app.take('/api/state');
    disconnect(app);
    app.get('code').value = '004281';
    app.get('pair').emit('submit');
    const pairing = app.take('/api/pair');
    assert.deepEqual(pairing.body, {code:'004281'});
    assert.equal(pairing.options.headers.Authorization, undefined);
    pairing.respond({token:newCode});
    await flush();
    assert.equal(app.requests[0].options.headers.Authorization, 'Bearer ' + newCode);
    await app.state({current:second});
    oldRequest.respond({}, 401);
    await pending;
    assert.equal(app.stored.get(pairingKey), newCode);
    assert.equal(app.get('remote').hidden, false);
    assert.equal(app.get('pair').hidden, true);
});

test('Manual pairing rejects invalid codes and shows failed attempts', async () => {
    const app = remote({savedCode:''});
    app.get('code').value = '12345';
    app.get('pair').emit('submit');
    assert.equal(app.requests.length, 0);
    assert.equal(app.get('pair-status').textContent, 'Invalid pairing code.');

    app.get('code').value = '004280';
    app.get('pair').emit('submit');
    assert.equal(app.get('connect').disabled, true);
    await app.respond('/api/pair', {}, 401);
    assert.equal(app.get('pair-status').textContent, 'Invalid pairing code.');
    assert.equal(app.get('connect').disabled, false);

    app.get('pair').emit('submit');
    await app.respond('/api/pair', {}, 429);
    assert.match(app.get('pair-status').textContent, /Too many attempts/);
});
test('Pairing links clear their token from the URL and localize the connection', async () => {
    const app = remote({language:'es-CL', hash:'#' + newCode, savedCode:''});
    assert.deepEqual(app.replacedPaths, ['/']);
    assert.equal(app.requests[0].options.headers.Authorization, 'Bearer ' + newCode);
    await app.state({current:track, playing:true});
    assert.equal(app.document.documentElement.lang, 'es');
    assert.equal(app.get('connection').textContent, 'Reproduciendo en Switch');
    assert.equal(app.stored.get(pairingKey), newCode);
});

test('Wi-Fi loss leaves the current page available and polling reconnects', async () => {
    const app = remote();
    await app.state({current:track});
    app.get('search-tab').emit('click');
    app.get('query').value = 'Keep this query';
    app.poll();
    app.take('/api/state').fail(new Error('Offline'));
    await flush();
    assert.equal(app.get('connection').textContent, 'Reconnecting…');
    assert.equal(app.get('remote').hidden, false);
    assert.equal(app.get('toggle').disabled, true);
    await app.state({current:track, playing:true});
    assert.equal(app.get('connection').textContent, 'Playing on Switch');
    assert.equal(app.get('search-panel').hidden, false);
    assert.equal(app.get('query').value, 'Keep this query');
});

test('Play is available with a stopped queue and disabled with an empty queue', async () => {
    const app = remote();
    const toggle = app.get('mini-toggle');
    await app.state({});
    assert.equal(toggle.getAttribute('aria-label'), 'Play');
    assert.equal(toggle.disabled, true);
    await app.state({current:track, playing:false});
    assert.equal(toggle.disabled, false);
    toggle.emit('click');
    await app.acknowledge('toggle', {}, {current:track, playing:true});
    assert.equal(toggle.getAttribute('aria-label'), 'Pause');
    assert.equal(toggle.disabled, false);
});

test('Grouped search filters locally and returns from collection detail to the same position', async () => {
    const app = remote();
    await app.state({});
    await search(app, {songs:[track], collections:[artist, album]});
    const groups = () => app.get('search-results').children.map(section => section.children[0].textContent);
    assert.deepEqual(groups(), ['Songs','Artists','Albums']);
    app.get('search-filters').children[3].emit('click');
    assert.deepEqual(groups(), ['Albums']);
    assert.equal(app.requests.length, 0);
    app.window.scrollY = 128;
    searchRow(app).children[0].children[0].emit('click');
    await app.acknowledge('open', {id:album.id, kind:'album'}, {}, {detail:album, songs:[track, second]});
    assert.equal(app.get('detail-panel').hidden, false);
    assert.equal(app.get('detail-title').textContent, 'Album one');
    assert.equal(app.get('detail-tracks').children.length, 2);
    app.get('detail-back').emit('click');
    assert.equal(app.get('search-panel').hidden, false);
    assert.equal(app.window.scrollY, 128);
    assert.equal(app.get('query').value, 'Track');
    assert.deepEqual(JSON.parse(app.stored.get('nx-remote-search-history')), ['Track']);
});

test('An older grouped search result cannot replace a newer search', async () => {
    const app = remote();
    await app.state({});
    app.get('search-tab').emit('click');
    app.get('query').value = 'Earlier';
    app.get('search').emit('submit');
    const earlier = app.take('/api/command');
    earlier.respond({accepted:true});
    await flush();
    await app.respond('/api/state', {home, receipts:{[earlier.body.receipt]:''}});
    const earlierResult = app.take('/api/result/' + earlier.body.receipt);

    app.get('query').value = 'Latest';
    app.get('search').emit('submit');
    await app.acknowledge('search', {query:'Latest', type:'all'}, {}, {songs:[second]});
    earlierResult.respond({songs:[track]});
    await flush();
    assert.equal(searchRow(app).children[1].children[0].children[0].children[0].textContent, second.title);
});

test('A horizontal swipe enqueues once and waits for the Switch to confirm it', async () => {
    const app = remote();
    await app.state({});
    await search(app);
    const row = searchRow(app);
    const body = row.children[1];
    const pointer = {pointerId:1, pointerType:'touch', isPrimary:true, target:body.children[0]};
    function move(dx, dy) {
        row.emit('pointerdown', {...pointer, clientX:10, clientY:10});
        row.emit('pointermove', {...pointer, clientX:10 + dx, clientY:10 + dy});
    }
    move(8, 90);
    row.emit('pointerup', {...pointer, clientX:18, clientY:100});
    move(40, 1);
    row.emit('pointerup', {...pointer, clientX:50, clientY:11});
    assert.equal(row.emit('click', {detail:1}).defaultPrevented, true);
    move(110, 1);
    row.emit('pointercancel', pointer);
    assert.equal(app.requests.length, 0);
    move(120, 2);
    row.emit('lostpointercapture', pointer); // Implicit capture transfers from the child to the row.
    assert.match(body.style.transform, /120px/);
    row.emit('pointerup', {...pointer, clientX:130, clientY:12});
    assert.equal(body.style.transform, '');
    row.emit('pointerdown', {...pointer, target:body.children[1], pointerId:2});
    assert.equal(row.emit('click', {detail:1}).defaultPrevented, false);
    assert.equal(app.get('message').textContent, 'Adding…');

    const command = app.take('/api/command');
    assert.equal(command.body.action, 'enqueue');
    assert.equal(command.body.id, track.id);
    command.respond({accepted:true});
    await flush();
    await app.respond('/api/state', {home});
    assert.equal(app.get('message').textContent, 'Adding…');
    await app.state({queue:{count:2, position:0, revision:2, undo:true}, receipts:{[command.body.receipt]:''}});
    assert.equal(app.get('message').textContent, 'Added to queue');
    assert.equal(app.get('feedback-undo').hidden, false);
    assert.equal(app.requests.length, 0);
});

test('Track actions offer Play Next while a plain tap sends Play Now', async () => {
    const app = remote();
    await app.state({});
    await search(app);
    const [play, more] = searchRow(app).children[1].children;
    more.emit('click');
    menuAction(app, 'Play next');
    await app.acknowledge('play_next', {id:track.id}, {});
    play.emit('click');
    await app.acknowledge('play_now', {id:track.id}, {});
});

test('Album replacement confirmation keeps the revision shown when it opened', async () => {
    const app = remote();
    await app.state({});
    await search(app, {collections:[album]});
    searchRow(app).children[0].children[0].emit('click');
    await app.acknowledge('open', {id:album.id, kind:'album'},
        {queue:{manual:true, revision:7}}, {detail:album, songs:[track]});
    app.get('detail-play').emit('click');
    assert.equal(app.get('confirm').open, true);
    assert.equal(app.requests.length, 0);
    await app.state({queue:{manual:true, revision:8}});
    app.get('confirm-form').emit('submit');
    await app.acknowledge('collection', {id:album.id, kind:'album', mode:'play', revision:7}, {});
});

test('Queue separates played tracks from upcoming tracks and supports drag and undo', async () => {
    const app = remote();
    const queue = {count:4, position:1, revision:7, path:'/api/queue/7', undo:true};
    await app.state({current:track, queue});
    app.get('search-tab').emit('click');
    app.get('queue-toggle').focus();
    app.get('queue-toggle').emit('click');
    await app.respond(queue.path, [{id:'past', title:'Past track'}, track, second, {id:'later', title:'Later track'}]);
    assert.equal(app.get('shell').inert, true);
    assert.equal(app.get('search-panel').hidden, false);
    assert.equal(app.get('played-tracks').children.length, 1);
    assert.equal(app.get('queue-tracks').children.length, 2);
    const [first, last] = app.get('queue-tracks').children;
    const handle = first.children[0].children[1];
    const pointer = {pointerId:2, isPrimary:true, button:0};
    handle.emit('pointerdown', pointer);
    app.pointerOver(last);
    handle.emit('pointermove', pointer);
    handle.emit('pointerup', pointer);
    await app.acknowledge('queue_move', {position:2, destination:3, revision:7}, {queue});
    app.get('queue-undo').emit('click');
    await app.acknowledge('queue_undo', {revision:7}, {queue});
    app.get('queue-close').emit('click');
    assert.equal(app.get('shell').inert, false);
    assert.equal(app.document.activeElement, app.get('queue-toggle'));
});

test('Favorites page load can be retried and retains the earlier tracks', async () => {
    const app = remote();
    await app.state({});
    app.get('home-favorites').emit('click');
    await app.acknowledge('favorites', {}, {favorites:{path:'/api/favorites/3/', pages:2}});
    await app.respond('/api/favorites/3/0', [track]);
    app.get('library-more').emit('click');
    await app.respond('/api/favorites/3/1', {}, 500);
    assert.equal(app.get('library-more').hidden, false);
    assert.equal(app.get('library-results').children.length, 1);
    app.get('library-more').emit('click');
    await app.respond('/api/favorites/3/1', [second]);
    assert.equal(app.get('library-results').children.length, 2);
    assert.equal(app.get('library-more').hidden, true);
});

test('Lyrics follow can be paused by scrolling and resumed on the active line', async () => {
    const app = remote();
    await app.state({current:track, playing:true});
    app.get('open-player').emit('click');
    app.get('open-lyrics').emit('click');
    const command = app.take('/api/command');
    assert.deepEqual(command.body, {action:'lyrics', id:track.id});
    command.respond({accepted:true});
    await app.respond('/api/state', {home, current:track, lyrics:{status:'ready', path:'/api/lyrics/1', activeLine:0}});
    await app.respond('/api/lyrics/1', ['First line','Second line']);
    const lines = app.get('lyrics-lines');
    assert.equal(lines.children[0].getAttribute('aria-current'), 'true');
    lines.emit('wheel');
    lines.scrollTop = 180;
    assert.equal(app.get('lyrics-follow').hidden, false);
    await app.state({current:track, lyrics:{status:'ready', path:'/api/lyrics/1', activeLine:1}});
    assert.equal(lines.children[0].getAttribute('aria-current'), null);
    assert.equal(lines.children[1].getAttribute('aria-current'), 'true');
    assert.equal(lines.scrollTop, 180);
    app.get('lyrics-follow').emit('click');
    assert.notEqual(lines.scrollTop, 180);
    assert.equal(app.get('lyrics-follow').hidden, true);
});

test('A delayed favorites page does not overwrite another library collection', async () => {
    const app = remote();
    await app.state({});
    app.get('library-tab').emit('click');
    await app.acknowledge('favorites', {}, {favorites:{path:'/api/favorites/1/', pages:1}});
    const favorites = app.take('/api/favorites/1/0');
    app.get('library-filters').children[1].emit('click');
    const playlist = {id:'list', kind:'playlist', title:'Playlist'};
    await app.acknowledge('library', {kind:'playlist', position:0}, {}, {collections:[playlist], more:false});
    favorites.respond([track]);
    await flush();
    const rows = app.get('library-results').children;
    assert.equal(rows.length, 1);
    const title = rows[0].children[0].children[0].children[0].children[0];
    assert.equal(title.textContent, 'Playlist');
});

test('Track changes discard an older lyric response and allow untimed lyrics', async () => {
    const app = remote();
    const firstLyrics = '/api/lyrics/old';
    const secondLyrics = '/api/lyrics/new';
    await app.state({current:track, lyrics:{status:'ready', path:firstLyrics, activeLine:0}});
    app.get('open-player').emit('click');
    app.get('open-lyrics').emit('click');
    const delayed = app.take(firstLyrics);
    await app.state({current:second, lyrics:{status:'ready', path:secondLyrics, activeLine:-1}});
    await app.respond(secondLyrics, ['Plain second-track lyrics']);
    delayed.respond(['Outdated lyric']);
    await flush();
    const lines = app.get('lyrics-lines');
    assert.equal(lines.children[0].textContent, 'Plain second-track lyrics');
    assert.equal(lines.children[0].getAttribute('aria-current'), null);
    assert.equal(app.get('lyrics-track').textContent, second.title);
});

test('Home fetches listening history and newly added albums when the first state has no shelves', async () => {
    const app = remote();
    await app.respond('/api/state', {});
    await app.acknowledge('home', {}, {});
    const shelves = app.get('home-shelves').children;
    assert.deepEqual(shelves.map(shelf => shelf.children[0].textContent), ['Play Again', 'Recently Added']);
    assert.equal(shelves[0].children[1].children[0].children[0].textContent, album.title);
});

test('Desktop Up Next leaves the library interactive and saves a named playlist', async () => {
    const app = remote({wide:true});
    const queue = {count:2, position:0, revision:4, path:'/api/queue/4'};
    await app.state({current:track, queue});
    app.get('search-tab').emit('click');
    app.get('queue-toggle').emit('click');
    await app.respond(queue.path, [track, second]);
    assert.equal(app.get('shell').inert, false);
    app.get('queue-save').emit('click');
    assert.equal(app.get('playlist-name').required, true);
    app.get('playlist-name').value = ' From Up Next ';
    app.get('confirm-form').emit('submit');
    await app.acknowledge('queue_save', {name:'From Up Next', revision:4}, {queue});
    assert.equal(app.get('queue-panel').hidden, false);
    assert.equal(app.get('search-panel').hidden, false);
    assert.equal(app.get('message').textContent, 'Playlist saved');
});

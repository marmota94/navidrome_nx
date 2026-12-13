'use strict';

const $ = id => document.getElementById(id);
const spanish = /^es\b/i.test(navigator.language);
const translations = {
 'Home':'Inicio', 'Search':'Buscar', 'Library':'Biblioteca', 'Connect to Switch':'Conectar a Switch',
 'Open Settings → Remote on your Switch, then scan the QR code or enter its 6-digit code.':'Abre Ajustes → Control remoto en tu Switch y escanea el código QR o introduce el código de seis dígitos.',
 '6-digit pairing code':'Código de vinculación de seis dígitos', 'Connect':'Conectar', 'Playing on Switch':'Reproduciendo en Switch',
 'Connected to Switch':'Conectado a Switch', 'Reconnecting…':'Reconectando…', 'Pair again':'Volver a vincular',
 'Cannot connect. Check your Switch and Wi-Fi.':'No se pudo conectar. Comprueba tu Switch y la conexión Wi-Fi.',
 'Invalid pairing code.':'Código de vinculación inválido.',
 'Too many attempts. Try again in 30 seconds.':'Demasiados intentos. Vuelve a intentarlo en 30 segundos.', 'Favorite songs':'Canciones favoritas',
 'Play Again':'Volver a escuchar', 'Recently Added':'Añadidos recientemente', 'No albums yet.':'Aún no hay álbumes.',
 'Try again':'Reintentar', 'Search the library':'Buscar en la biblioteca', 'Songs, artists, albums':'Canciones, artistas, álbumes',
 'All':'Todo', 'Songs':'Canciones', 'Artists':'Artistas', 'Albums':'Álbumes', 'Favorites':'Favoritos',
 'Playlists':'Listas', 'Recent searches':'Búsquedas recientes', 'Clear history':'Borrar historial',
 'Shuffle favorites':'Mezclar favoritos', 'Load more':'Cargar más', '← Back':'← Volver', 'Album':'Álbum',
 'Artist':'Artista', 'Playlist':'Lista', 'Play':'Reproducir', 'Pause':'Pausar', 'Next':'Siguiente', 'Previous':'Anterior',
 'Shuffle':'Mezclar', 'Queue':'Cola', 'Up Next':'A continuación', 'Played':'Reproducidas',
 'Clear upcoming':'Borrar próximas pistas', 'Save as playlist':'Guardar como lista', 'Playlist name':'Nombre de la lista',
 'View queue':'Ver cola', 'Undo':'Deshacer', 'Now Playing':'En reproducción', 'Lyrics':'Letra',
 'Resume follow':'Reanudar seguimiento', 'Cancel':'Cancelar', 'Continue':'Continuar',
 'Nothing queued yet.':'La cola está vacía.', 'Choose music':'Elige música', 'No upcoming tracks.':'No hay próximas pistas.',
 'No results found.':'No se encontraron resultados.', 'No favorite songs yet.':'Aún no hay canciones favoritas.',
 'Loading…':'Cargando…', 'Adding…':'Añadiendo…', 'Added to queue':'Añadido a la cola', 'Playing next':'Suena a continuación',
 'Could not confirm that action. Check the Switch before retrying.':'No se pudo confirmar la acción. Comprueba el Switch antes de reintentar.',
 'The command could not be sent.':'No se pudo enviar el comando.', 'Switch settings':'Ajustes de Switch', 'Disconnect':'Desconectar',
 'Add to queue':'Añadir a la cola', 'Play next':'Reproducir después', 'Play now':'Reproducir ahora',
 'More actions':'Más acciones', 'Reorder':'Reordenar', 'Move up':'Subir', 'Move down':'Bajar', 'Remove':'Quitar', 'Removed from queue':'Eliminado de la cola',
 'Playing now':'Reproduciendo ahora', 'Queue updated':'Cola actualizada', 'Playlist saved':'Lista guardada', 'Queue restored':'Cola restaurada',
 'Replace upcoming tracks?':'¿Reemplazar las próximas pistas?', 'This starts a new queue and replaces the tracks you added.':'Esto inicia una cola nueva y reemplaza las pistas que añadiste.',
 'Replace queue':'Reemplazar cola', 'This keeps the current track and removes everything after it.':'Esto conserva la pista actual y elimina las siguientes.',
 'Save':'Guardar', 'Save the current queue in Navidrome.':'Guarda la cola actual en Navidrome.',
 'Go to album':'Ir al álbum', 'Go to artist':'Ir al artista', 'Stop playback':'Detener reproducción',
 'Add favorite':'Añadir a favoritos', 'Remove favorite':'Quitar de favoritos', 'Favorite saved':'Guardado en favoritos',
 'Favorite removed':'Eliminado de favoritos', 'Choose a track to see its lyrics.':'Elige una pista para ver su letra.',
 'No lyrics available for this track.':'No hay letra disponible para esta pista.', 'Could not load lyrics.':'No se pudo cargar la letra.',
 'Could not load the queue.':'No se pudo cargar la cola.', 'Close queue':'Cerrar cola', 'Close player':'Cerrar reproductor',
 'Close lyrics':'Cerrar letra', 'Close actions':'Cerrar acciones', 'Dismiss':'Cerrar', 'Playback position':'Posición de reproducción',
 'More playback actions':'Más acciones de reproducción', 'Remote navigation':'Navegación del control remoto',
 'Filter search results':'Filtrar resultados de búsqueda', 'Library sections':'Secciones de biblioteca'
};
const t = word => (spanish && translations[word]) || word;
for (const node of document.querySelectorAll('[id]')) {
 if (node.children.length === 0 && translations[node.textContent]) node.textContent = t(node.textContent);
 for (const attribute of ['aria-label', 'placeholder']) {
  const value = node.getAttribute(attribute);
  if (translations[value]) node.setAttribute(attribute, t(value));
 }
}
document.documentElement.lang = spanish ? 'es' : 'en';

const pairingKey = 'nx-remote-code';
const searchKey = 'nx-remote-search-history';
let savedSearches = [];
try { savedSearches = JSON.parse(localStorage.getItem(searchKey) || '[]').filter(value => typeof value === 'string'); } catch (_) {}
let token = localStorage.getItem(pairingKey) || '';
if (/^#[0-9a-f]{32}$/i.test(location.hash)) {
 token = location.hash.slice(1).toLowerCase();
 history.replaceState(null, '', location.pathname);
}
const makeSession = value => ({token: value, controller: new AbortController(), pending: new Map()});
let session = token ? makeSession(token) : null;
let page = 'home';
let searchFilter = 'all';
let libraryFilter = 'favorites';
let pages = {};
let details = [];
let latest = {};
let queueData;
let favorites;
let libraryRequest = 0;
let searchRequest = 0;
let feedbackTimer;
let feedbackUndoRevision;
let confirmAction;
let lyrics;
let seekingTrack;
let queueOpenedBy;
let serial = 0;
const receiptPrefix = Date.now().toString(36) + Math.random().toString(36).slice(2);
const tabs = ['home', 'search', 'library'];
const kindName = {album:'Album', artist:'Artist', playlist:'Playlist'};
const plural = {song:'Songs', artist:'Artists', album:'Albums', playlist:'Playlists', favorites:'Favorites', all:'All'};

function create(tag, text, className) {
 const node = document.createElement(tag);
 if (text) node.textContent = text;
 if (className) node.className = className;
 return node;
}
function button(text, callback, className, label) {
 const node = create('button', t(text), className);
 node.type = 'button';
 if (label) node.setAttribute('aria-label', label);
 node.addEventListener('click', callback);
 return node;
}
function status(id, message = '') { $(id).textContent = t(message); }
function clock(seconds) {
 const value = Math.max(0, Math.floor(seconds || 0));
 return Math.floor(value / 60) + ':' + String(value % 60).padStart(2, '0');
}
function feedback(message, options = {}) {
 clearTimeout(feedbackTimer);
 $('feedback').hidden = !message;
 $('feedback-queue').hidden = !options.queue;
 $('feedback-undo').hidden = !options.undo;
 feedbackUndoRevision = options.undoRevision;
 status('message', message);
 status('queue-feedback', $('queue-panel').hidden ? '' : message);
 status('player-feedback', $('player').open ? message : '');
 if (options.fade) feedbackTimer = setTimeout(() => feedback(''), 6500);
}
function disconnect(message = '') {
 const old = session;
 session = null;
 old?.controller.abort();
 old?.art?.forEach(({url}) => { if (url) URL.revokeObjectURL(url); });
 old?.pending.forEach(({reject}) => reject(new Error(t(message))));
 localStorage.removeItem(pairingKey);
 $('pair').hidden = false;
 $('remote').hidden = $('dock').hidden = $('device').hidden = true;
 for (const id of ['player','lyrics-panel','confirm','menu']) if ($(id).open) $(id).close();
 closeQueue(false);
 feedback('');
 status('pair-status', message);
 $('code').value = '';
 latest = {};
 favorites = queueData = lyrics = undefined;
 for (const id of ['mini-image','player-image','detail-image']) artwork($(id), '');
 searchResults = undefined;
 libraryCache.clear();
 pages = {};
 details = [];
 openTab('home');
 $('home-shelves').replaceChildren();
 $('search-results').replaceChildren();
 $('library-results').replaceChildren();
 $('query').value = '';
 drawRecentSearches();
}
function connection(online) {
 const playing = latest.playing && !latest.paused;
 const text = online ? playing ? 'Playing on Switch' : 'Connected to Switch' : 'Reconnecting…';
 status('connection', text);
 status('home-playing', text);
 $('device').toggleAttribute('data-offline', !online);
 $('device').hidden = false;
 if (session) session.online = online;
}
async function request(active, path, body, image = false) {
 const originalSignal = active.controller.signal;
 const signal = typeof AbortSignal !== 'undefined' && AbortSignal.any && AbortSignal.timeout
  ? AbortSignal.any([originalSignal, AbortSignal.timeout(8000)]) : originalSignal;
 const response = await fetch(path, {
  method: body ? 'POST' : 'GET',
  headers: {...(active.token ? {Authorization:'Bearer ' + active.token} : {}),
   ...(body ? {'Content-Type':'application/json'} : {})},
  body: body ? JSON.stringify(body) : undefined,
  cache: 'no-store',
  signal
 });
 if (response.status === 401 && active === session) disconnect('Pair again');
 if (!response.ok) {
  const error = new Error(t('The command could not be sent.'));
  error.http = response.status;
  throw error;
 }
 return image ? response.blob() : response.json();
}
function command(action, fields = {}) {
 const active = session;
 if (!active) return Promise.reject(new Error(t('Pair again')));
 const receipt = receiptPrefix + '-' + (++serial);
 return new Promise((resolve, reject) => {
  active.pending.set(receipt, {resolve, reject, action, deadline: Date.now() + 90000});
  request(active, '/api/command', {action, ...fields, receipt}).then(poll).catch(error => {
   if (session !== active) return;
   if (error.http) {
    active.pending.delete(receipt);
    reject(error);
   } else {
    connection(false);
   }
  });
 });
}
async function send(action, fields = {}, messages = {}) {
 const active = session;
 if (messages.pending) feedback(messages.pending);
 try {
  const state = await command(action, fields);
  if (session === active && messages.done) feedback(messages.done, {queue: messages.queue, undo: state.queue?.undo && messages.undo,
   undoRevision:state.queue?.revision, fade:true});
  return state;
 } catch (error) {
  if (session === active) feedback(error.message, {fade: true});
 }
}
function settleCommands(active, state) {
 for (const [receipt, pending] of active.pending) {
  if (Object.hasOwn(state.receipts || {}, receipt)) {
   active.pending.delete(receipt);
   const error = state.receipts[receipt];
   if (error) pending.reject(new Error(error));
   else if (['search','open','library'].includes(pending.action)) {
    request(active, '/api/result/' + receipt).then(result => {
     if (session === active) pending.resolve(result);
     else pending.reject(new Error(t('Pair again')));
    }, pending.reject);
   } else pending.resolve(state);
  } else if (Date.now() > pending.deadline) {
   active.pending.delete(receipt);
   pending.reject(new Error(t('Could not confirm that action. Check the Switch before retrying.')));
  }
 }
}

function openTab(next) {
 const current = details.length ? 'detail' : page;
 pages[current] = window.scrollY;
 details = [];
 page = next;
 showPanel(next);
 window.scrollTo(0, pages[next] || 0);
 if (!session || $('remote').hidden) return;
 if (next === 'home') loadHome();
 if (next === 'library') loadLibrary(false, libraryFilter === 'favorites' && current !== 'library');
}
function showPanel(name) {
 for (const id of [...tabs, 'detail']) $(id + '-panel').hidden = id !== name;
 for (const id of tabs) {
  if (page === id) $(id + '-tab').setAttribute('aria-current', 'page');
  else $(id + '-tab').removeAttribute('aria-current');
 }
}
function chips(id, kinds, selected, onSelect) {
 $(id).replaceChildren(...kinds.map(kind => {
  const node = button(plural[kind], () => onSelect(kind));
  node.setAttribute('aria-pressed', String(selected === kind));
  return node;
 }));
}
function albumShelf(container, label, items = []) {
 const section = create('section');
 section.append(create('h2', t(label)));
 if (items.length) {
  const grid = create('div', '', 'cards');
  for (const entry of items) {
   const tile = button('', () => openDetail(entry));
   tile.append(create('strong', entry.title));
   if (entry.artist) tile.append(create('small', entry.artist));
   grid.append(tile);
  }
  section.append(grid);
 } else section.append(create('p', t('No albums yet.'), 'muted'));
 container.append(section);
}
async function loadHome(force = false) {
 const active = session;
 if (!active || active.homePending || (active.homeReady && !force)) return;
 active.homePending = true;
 $('home-retry').hidden = true;
 status('home-status', 'Loading…');
 try {
  const state = latest.home && !force ? latest : await command('home');
  if (active !== session) return;
  $('home-shelves').replaceChildren();
  albumShelf($('home-shelves'), 'Play Again', state.home?.recent);
  albumShelf($('home-shelves'), 'Recently Added', state.home?.newest);
  active.homeReady = true;
  status('home-status');
 } catch (error) {
  if (active !== session) return;
  status('home-status', error.message);
  $('home-retry').hidden = false;
 } finally { active.homePending = false; }
}
function drawRecentSearches() {
 const list = $('recent-searches');
 list.replaceChildren();
 if (!savedSearches.length) return;
 list.append(create('h2', t('Recent searches')));
 for (const query of savedSearches) {
  const item = button('', () => { $('query').value = query; runSearch(query); });
  item.textContent = query;
  list.append(item);
 }
 list.append(button('Clear history', () => {
  savedSearches = [];
  localStorage.removeItem(searchKey);
  drawRecentSearches();
 }, 'quiet'));
}
let searchResults;
function renderSearch() {
 const element = $('search-results');
 element.replaceChildren();
 $('recent-searches').hidden = !!searchResults;
 if (!searchResults) return;
 const groups = searchFilter === 'all' ? ['song','artist','album'] : [searchFilter];
 let matches = false;
 for (const kind of groups) {
  const entries = searchResults.filter(entry => (entry.kind || 'song') === kind);
  if (!entries.length) continue;
  matches = true;
  const section = create('section');
  section.append(create('h2', t(plural[kind])));
  const list = create('ul', '', 'tracks');
  entries.forEach(entry => list.append(trackRow(entry)));
  section.append(list);
  element.append(section);
 }
 status('search-status', matches ? '' : 'No results found.');
}
async function runSearch(query) {
 const active = session;
 const generation = ++searchRequest;
 if (!query) { searchResults = undefined; renderSearch(); status('search-status'); return; }
 if (!active) return;
 status('search-status', 'Loading…');
 try {
  const state = await command('search', {query, type:'all'});
  if (session !== active || generation !== searchRequest) return;
  searchResults = [...(state.songs || []), ...(state.collections || [])];
  savedSearches = [query, ...savedSearches.filter(old => old !== query)].slice(0, 8);
  localStorage.setItem(searchKey, JSON.stringify(savedSearches));
  drawRecentSearches();
  renderSearch();
 } catch (error) {
  if (session === active && generation === searchRequest) status('search-status', error.message);
 }
}

async function loadFavoritePage(active, model) {
 if (model.pending || model.next >= model.pages) return;
 model.pending = true;
 $('library-more').disabled = true;
 try {
  const tracks = await request(active, model.path + model.next);
  if (session !== active || favorites !== model) return;
  model.tracks.push(...tracks);
  ++model.next;
  if (libraryFilter === 'favorites') showLibraryTracks(model.tracks, model.next < model.pages);
 } catch (error) {
  if (active === session && libraryFilter === 'favorites') {
   status('library-status', error.message);
   $('library-more').hidden = false;
   status('library-more', 'Try again');
  }
 } finally {
  model.pending = false;
  if (active === session) $('library-more').disabled = false;
 }
}
let libraryCache = new Map();
let libraryLoading = false;
function showLibraryTracks(tracks, more) {
 $('library-results').replaceChildren(...tracks.map(entry => trackRow(entry)));
 $('library-more').hidden = !more;
 status('library-more', 'Load more');
 status('library-status', tracks.length ? '' : libraryFilter === 'favorites' ? 'No favorite songs yet.' : 'No results found.');
}
async function loadLibrary(more = false, refreshFavorites = false) {
 const active = session;
 if (!active) return;
 const filter = libraryFilter;
 $('shuffle').hidden = filter !== 'favorites';
 if (filter === 'favorites' && favorites && !refreshFavorites) {
  if (more && favorites.path) await loadFavoritePage(active, favorites);
  else showLibraryTracks(favorites.tracks, favorites.next < favorites.pages);
  return;
 }
 const old = libraryCache.get(filter);
 if (old && !more && filter !== 'favorites') { showLibraryTracks(old.tracks, old.more); return; }
 if (libraryLoading && more) return;
 const generation = ++libraryRequest;
 libraryLoading = true;
 if (!more && !(filter === 'favorites' && favorites)) $('library-results').replaceChildren();
 $('library-more').hidden = true;
 status('library-status', 'Loading…');
 try {
  if (filter === 'favorites') {
   const state = await command('favorites');
   if (session !== active || generation !== libraryRequest) return;
   if (favorites && favorites.path === state.favorites?.path) {
    showLibraryTracks(favorites.tracks, favorites.next < favorites.pages);
    return;
   }
   favorites = {tracks:[], next:0, ...state.favorites};
   if (favorites.pages) await loadFavoritePage(active, favorites);
   else showLibraryTracks([], false);
  } else {
   const position = more && old ? old.position + 50 : 0;
   const state = await command('library', {kind:filter, position});
   if (session !== active || generation !== libraryRequest) return;
   const tracks = [...(more ? old?.tracks || [] : []), ...(state.collections || [])];
   libraryCache.set(filter, {tracks, position, more:state.more});
   showLibraryTracks(tracks, state.more);
  }
 } catch (error) {
  if (session === active && generation === libraryRequest) {
   status('library-status', error.message);
   $('library-more').hidden = false;
   status('library-more', 'Try again');
  }
 } finally { if (generation === libraryRequest) libraryLoading = false; }
}
function selectLibrary(kind) {
 libraryFilter = kind;
 ++libraryRequest;
 libraryLoading = false;
 chips('library-filters', ['favorites','playlist','album','artist'], kind, selectLibrary);
 loadLibrary();
}
function detailData() { return details[details.length - 1]; }
async function openDetail(entry) {
 const active = session;
 const origin = page;
 const level = details.length;
 const state = await send('open', {id:entry.id, kind:entry.kind}, {pending:'Loading…'});
 if (!state?.detail || session !== active) return;
 feedback('');
 if (page !== origin || details.length !== level) return;
 if (level) detailData().scroll = window.scrollY;
 else pages[page] = window.scrollY;
 details.push({entry:state.detail, tracks:[...(state.collections || []), ...(state.songs || [])], scroll:0});
 drawDetail();
}
function drawDetail() {
 const model = detailData();
 if (!model) {
  showPanel(page);
  window.scrollTo(0, pages[page] || 0);
  return;
 }
 const {entry, tracks} = model;
 showPanel('detail');
 status('detail-kind', kindName[entry.kind]);
 $('detail-title').textContent = entry.title;
 const duration = entry.duration || tracks.reduce((sum, track) => sum + (track.duration || 0), 0);
 $('detail-meta').textContent = [entry.artist, entry.kind === 'artist' ? '' :
  ((entry.count || tracks.length) + (spanish ? ' pistas' : ' tracks')), duration ? clock(duration) : ''].filter(Boolean).join(' · ');
 artwork($('detail-image'), entry.art);
 $('detail-actions').hidden = entry.kind === 'artist' || !tracks.length;
 $('detail-tracks').replaceChildren(...tracks.map((track, index) => trackRow(track, entry.kind === 'artist' ? undefined : index + 1)));
 window.scrollTo(0, model.scroll);
}
function collection(mode) {
 const entry = detailData()?.entry;
 if (!entry) return;
 const replacing = mode === 'play' || mode === 'shuffle';
 const run = revision => send('collection', {id:entry.id, kind:entry.kind, mode,
  ...(replacing ? {revision} : {})},
 replacing ? {pending:'Loading…', done:'Queue updated'} :
  {pending:'Adding…', done:mode === 'next' ? 'Playing next' : 'Added to queue', queue:true, undo:true});
 if (replacing) replacePrompt(run);
 else run();
}

function trackRow(entry, index) {
 const row = create('li', '', 'track');
 const body = create('div', '', 'track-body');
 const isSong = !entry.kind || entry.kind === 'song';
 const play = button('', () => isSong ? send('play_now', {id:entry.id}, {pending:'Loading…', done:'Playing now'}) : openDetail(entry), 'track-play');
 if (index) play.append(create('span', String(index), 'track-index'));
 play.append(trackCopy(entry));
 if (isSong) {
  row.classList.add('swipeable');
  const underlay = create('span', t('Add to queue'), 'swipe-background');
  underlay.setAttribute('aria-hidden', 'true');
  row.append(underlay);
  const actions = button('⋯', () => trackMenu(entry), 'icon track-actions', t('More actions') + ' · ' + entry.title);
  body.append(play, actions);
  swipe(row, body, () => enqueue(entry));
 } else body.append(play);
 row.append(body);
 return row;
}
function trackCopy(entry) {
 const copy = create('span', '', 'track-copy');
 copy.append(create('strong', entry.title));
 if (entry.artist) copy.append(create('small', entry.artist));
 return copy;
}
function swipe(row, body, add) {
 let gesture;
 let blockClick = false;
 const reset = () => { gesture = undefined; body.style.transform = ''; };
 row.addEventListener('pointerdown', event => {
  blockClick = false;
  if (event.pointerType !== 'touch' || !event.isPrimary || event.target.closest('.track-actions')) return;
  gesture = {id:event.pointerId, x:event.clientX, y:event.clientY, delta:0};
 });
 row.addEventListener('pointermove', event => {
  if (gesture?.id !== event.pointerId) return;
  const dx = event.clientX - gesture.x;
  const dy = Math.abs(event.clientY - gesture.y);
  if (!gesture.dragging) {
   if (dy > 10 && dy >= Math.abs(dx)) { reset(); return; }
   if (Math.abs(dx) < 10 || dy >= Math.abs(dx)) return;
   // Suppress the synthetic click for swipes in either direction.
   gesture.dragging = true;
   blockClick = true;
   row.setPointerCapture(event.pointerId);
  }
  gesture.delta = Math.max(0, dx);
  body.style.transform = 'translateX(' + Math.min(180, gesture.delta) + 'px)';
 });
 row.addEventListener('pointerup', event => {
  if (gesture?.id !== event.pointerId) return;
  const committed = gesture.dragging && event.clientX - gesture.x >= Math.min(90, row.clientWidth * .28);
  reset();
  if (committed) add();
 });
 row.addEventListener('pointercancel', reset);
 row.addEventListener('lostpointercapture', event => {
  // Transferring implicit touch capture from a child also fires this event.
  if (event.target === row) reset();
 });
 row.addEventListener('click', event => {
  if (!blockClick || !event.detail) return;
  blockClick = false;
  event.preventDefault();
  event.stopImmediatePropagation();
 }, true);
}
function enqueue(entry, next = false) {
 return send(next ? 'play_next' : 'enqueue', {id:entry.id}, {
  pending:'Adding…', done:next ? 'Playing next' : 'Added to queue', queue:true, undo:true
 });
}
function trackMenu(entry) {
 menu(entry.title, [
  ['Play now', () => send('play_now', {id:entry.id}, {pending:'Loading…', done:'Playing now'})],
  ['Play next', () => enqueue(entry, true)],
  ['Add to queue', () => enqueue(entry)]
 ]);
}
function menu(title, actions) {
 $('menu-title').textContent = t(title);
 $('menu-actions').replaceChildren(...actions.map(([label, callback]) => button(label, () => {
  $('menu').close();
  callback();
 })));
 $('menu').showModal();
}
function confirm(title, description, label, callback, name = false) {
 status('confirm-title', title);
 status('confirm-description', description);
 status('confirm-accept', label);
 $('playlist-name-label').hidden = $('playlist-name').hidden = !name;
 $('playlist-name').required = name;
 $('playlist-name').value = '';
 confirmAction = callback;
 $('confirm').showModal();
}
function replacePrompt(run) {
 const revision = latest.queue?.revision || 0;
 if (latest.queue?.manual) confirm('Replace upcoming tracks?', 'This starts a new queue and replaces the tracks you added.', 'Replace queue', () => run(revision));
 else run(revision);
}

function queueMenu(track, position, revision, total, current) {
 const edit = (action, done) => () => send(action, {position, revision}, {done, undo:true, fade:true});
 const items = [['Play now', edit('queue_play')]];
 if (position > current + 1) items.push(['Move up', edit('queue_up', 'Queue updated')]);
 if (position > current && position < total - 1) items.push(['Move down', edit('queue_down', 'Queue updated')]);
 if (position !== current) items.push(['Remove', edit('queue_remove', 'Removed from queue')]);
 menu(track.title, items);
}
function drag(handle, row, index, info) {
 let pointer;
 let target;
 let moved = false;
 handle.addEventListener('click', event => {
  if (moved && event.detail) {
   event.preventDefault();
   event.stopImmediatePropagation();
  }
 }, true);
 function reset() {
  target?.classList.remove('drag-target');
  target = pointer = undefined;
 }
 handle.addEventListener('pointerdown', event => {
  if (!event.isPrimary || event.button !== 0) return;
  moved = false;
  pointer = event.pointerId;
  handle.setPointerCapture(pointer);
 });
 handle.addEventListener('pointermove', event => {
  if (pointer !== event.pointerId) return;
  target?.classList.remove('drag-target');
  const found = document.elementFromPoint(event.clientX, event.clientY)?.closest('[data-queue-index]');
  target = found && found !== row ? found : undefined;
  if (target) moved = true;
  target?.classList.add('drag-target');
 });
 handle.addEventListener('pointerup', event => {
  if (pointer !== event.pointerId) return;
  const destination = target ? Number(target.dataset.queueIndex) : index;
  reset();
  if (destination !== index) send('queue_move', {position:index, destination, revision:info.revision}, {done:'Queue updated', undo:true});
 });
 handle.addEventListener('pointercancel', reset);
 handle.addEventListener('lostpointercapture', reset);
}
function queueRow(track, index, info, past) {
 const row = create('li', '', 'track');
 const body = create('div', '', 'track-body');
 const play = button('', () => send('queue_play', {position:index, revision:info.revision}), 'track-play');
 play.append(create('span', String(index + 1), 'track-index'), trackCopy(track));
 body.append(play);
 if (!past) {
  row.dataset.queueIndex = index;
  const handle = button('⠿', () => queueMenu(track, index, info.revision, info.count, info.position),
   'icon drag-handle', t('Reorder') + ' · ' + track.title);
  drag(handle, row, index, info);
  body.append(handle);
 }
 body.append(button('⋯', () => queueMenu(track, index, info.revision, info.count, info.position),
  'icon track-actions', t('More actions') + ' · ' + track.title));
 row.append(body);
 return row;
}
function paintQueue(info, tracks) {
 const playing = tracks[info.position];
 const activeElement = document.activeElement;
 const existing = activeElement?.closest?.('[data-queue-index]');
 const nextIndex = existing?.dataset.queueIndex;
 $('queue-current').replaceChildren();
 if (playing) $('queue-current').append(create('small', t('Now Playing')), trackCopy(playing));
 const upcoming = tracks.slice(info.position + 1);
 $('queue-tracks').replaceChildren(...upcoming.map((track, i) => queueRow(track, info.position + i + 1, info, false)));
 $('played-tracks').replaceChildren(...tracks.slice(0, info.position).map((track, i) => queueRow(track, i, info, true)));
 if (nextIndex != null && activeElement !== document.activeElement) {
  const target = $('queue-tracks').querySelector('[data-queue-index="' + Number(nextIndex) + '"] button');
  (target || $('queue-close')).focus({preventScroll:true});
 }
 $('queue-played').hidden = !info.position;
 $('queue-actions').hidden = !tracks.length && !info.undo;
 $('queue-undo').hidden = !info.undo;
 $('queue-clear').disabled = !upcoming.length;
 $('queue-save').disabled = !tracks.length;
 status('queue-status', !tracks.length ? 'Nothing queued yet.' : upcoming.length ? '' : 'No upcoming tracks.');
}
async function renderQueue(info = {}, retry = false) {
 const active = session;
 if (!active || $('queue-panel').hidden) return;
 const key = [info.path, info.position, !!info.undo].join(':');
 if (!retry && queueData?.key === key) return;
 const model = {key, path:info.path, tracks:queueData?.path === info.path ? queueData.tracks : undefined};
 queueData = model;
 $('queue-retry').hidden = true;
 if (!info.count || !info.path) { paintQueue(info, []); return; }
 if (model.tracks) { paintQueue(info, model.tracks); return; }
 status('queue-status', 'Loading…');
 $('queue-actions').hidden = true;
 try {
  const tracks = await request(active, info.path);
  if (active !== session || queueData !== model) return;
  model.tracks = tracks;
  paintQueue(info, tracks);
 } catch (_) {
  if (active === session && queueData === model) {
   status('queue-status', 'Could not load the queue.');
   $('queue-retry').hidden = false;
  }
 }
}
function openQueue(toggle = false) {
 if ($('player').open) $('player').close();
 if (!$('queue-panel').hidden) {
  if (toggle) closeQueue();
  else $('queue-close').focus({preventScroll:true});
  return;
 }
 queueOpenedBy = document.activeElement;
 $('queue-panel').hidden = $('queue-scrim').hidden = false;
 $('queue-toggle').setAttribute('aria-expanded', 'true');
 syncQueueMode();
 $('queue-close').focus({preventScroll:true});
 renderQueue(latest.queue);
}
const docked = window.matchMedia('(min-width: 900px)');
function syncQueueMode() {
 const modal = !docked.matches && !$('queue-panel').hidden;
 $('shell').inert = modal;
 if (modal) $('queue-panel').setAttribute('role', 'dialog');
 else $('queue-panel').removeAttribute('role');
 $('queue-panel').setAttribute('aria-modal', String(modal));
}
function closeQueue(restoreFocus = true) {
 $('queue-panel').hidden = $('queue-scrim').hidden = true;
 status('queue-feedback');
 $('queue-toggle').setAttribute('aria-expanded', 'false');
 syncQueueMode();
 if (restoreFocus && queueOpenedBy) {
  const target = queueOpenedBy.closest('dialog:not([open])') ? $('queue-toggle') : queueOpenedBy;
  target.focus({preventScroll:true});
 }
 queueOpenedBy = undefined;
}
function editQueue(action, fields = {}, messages = {}) {
 return send(action, {revision:latest.queue?.revision || 0, ...fields}, messages);
}
function undoQueue(fields = {}) { editQueue('queue_undo', fields, {done:'Queue restored', queue:true}); }
function artwork(image, path) {
 path ||= '';
 if (image.dataset.path === path) return;
 image.dataset.path = path;
 image.hidden = true;
 image.removeAttribute('src');
 if (!path || !session) return;
 const active = session;
 active.art ||= new Map();
 let cached = active.art.get(path);
 if (!cached) {
  cached = {request:request(active, path, undefined, true).then(blob => {
   if (session === active) cached.url = URL.createObjectURL(blob);
   return cached.url;
  })};
  active.art.set(path, cached);
  if (active.art.size > 8) {
   const [oldPath, old] = active.art.entries().next().value;
   active.art.delete(oldPath);
   old.request.then(url => { if (url) URL.revokeObjectURL(url); }).catch(() => {});
  }
 }
 cached.request.then(url => {
  if (session !== active || image.dataset.path !== path || !url) return;
  image.src = url;
  image.hidden = false;
 }).catch(() => {
  if (active.art.get(path) === cached) active.art.delete(path);
  if (session === active && image.dataset.path === path) delete image.dataset.path;
 });
}

function setToggle(id, playing) {
 const node = $(id);
 node.textContent = playing ? '❚❚' : '▶';
 node.setAttribute('aria-label', t(playing ? 'Pause' : 'Play'));
 node.disabled = !latest.current || !session?.online || (!!latest.busy && !latest.playing);
}
function renderPlayer() {
 const {current, queue, playing, paused, elapsed, seekable, busy} = latest;
 const name = current?.title || t('Choose music');
 for (const id of ['title','mini-title','home-track']) $(id).textContent = name;
 for (const id of ['artist','mini-artist','home-artist']) $(id).textContent = current?.artist || '';
 artwork($('mini-image'), current?.art);
 if ($('player').open) artwork($('player-image'), current?.art);
 for (const id of ['mini-toggle','toggle']) setToggle(id, playing && !paused);
 for (const id of ['mini-next','next']) $(id).disabled = !session?.online || busy || !queue?.count || queue.position + 1 >= queue.count;
 $('previous').disabled = !session?.online || busy || !queue?.position;
 $('favorite-track').disabled = !current;
 $('favorite-track').textContent = current?.starred ? '♥' : '♡';
 $('favorite-track').setAttribute('aria-label', t(current?.starred ? 'Remove favorite' : 'Add favorite'));
 $('favorite-track').setAttribute('aria-pressed', String(!!current?.starred));
 $('queue-count').textContent = queue?.count ? Math.max(0, queue.count - queue.position - 1) : '';
 $('mini-progress').style.width = current?.duration ? Math.min(100, (elapsed || 0) / (current.duration * 10)) + '%' : '0';
 const slider = $('seek');
 if (seekingTrack && seekingTrack !== current?.id) seekingTrack = undefined;
 if (!seekingTrack) {
  slider.max = current?.duration ? current.duration * 1000 - 1 : 1;
  slider.value = elapsed || 0;
  $('elapsed').textContent = clock((elapsed || 0) / 1000);
 }
 slider.disabled = !seekable || !session?.online || !!busy;
 $('duration').textContent = clock(current?.duration);
}
function openPlayer() {
 if (!docked.matches) closeQueue(false);
 status('player-feedback');
 $('player').showModal();
 renderPlayer();
}
function openLyrics() {
 $('player').close();
 $('lyrics-panel').showModal();
 renderLyrics(latest);
 poll();
}
function lyricStatus(message, retry = false) {
 status('lyrics-status', message);
 $('lyrics-status').hidden = !message;
 $('lyrics-retry').hidden = !retry;
 $('lyrics-lines').hidden = !!message;
}
function highlight() {
 const list = $('lyrics-lines');
 const active = lyrics?.line ?? -1;
 Array.from(list.children).forEach((node, index) => {
  if (index === active) node.setAttribute('aria-current', 'true');
  else if (index === lyrics.previousLine) node.removeAttribute('aria-current');
 });
 if (lyrics) lyrics.previousLine = active;
 const node = list.children[active];
 if (!node || !lyrics.follow) return;
 const top = node.getBoundingClientRect().top - list.getBoundingClientRect().top + list.scrollTop;
 list.scrollTop = top - (list.clientHeight - node.offsetHeight) / 2;
}
async function renderLyrics(state, retry = false) {
 if (!$('lyrics-panel').open) return;
 const active = session;
 const track = state.current;
 const source = state.lyrics;
 $('lyrics-track').textContent = track?.title || '';
 if (lyrics?.id !== track?.id) {
  lyrics = {id:track?.id, follow:true};
  $('lyrics-lines').replaceChildren();
  $('lyrics-follow').hidden = true;
 }
 if (!track) { lyricStatus('Choose a track to see its lyrics.'); return; }
 const model = lyrics;
 if (source?.status === 'unavailable') { lyricStatus('No lyrics available for this track.'); return; }
 if (source?.status === 'error' && !retry) { lyricStatus('Could not load lyrics.', true); return; }
 if (source?.status === 'ready') {
  model.line = source.activeLine;
  if (model.path !== source.path || retry) {
   if (model.fetching) return;
   model.path = source.path;
   model.fetching = true;
   lyricStatus('Loading…');
   try {
    const lines = await request(active, source.path);
    if (session !== active || lyrics !== model) return;
    $('lyrics-lines').replaceChildren(...lines.map(text => create('li', text)));
    lyricStatus('');
   } catch (_) {
    if (session === active && lyrics === model) lyricStatus('Could not load lyrics.', true);
   } finally { model.fetching = false; }
  }
  if (!model.fetching && model.previousLine !== model.line) highlight();
 } else if (!model.requested || retry) {
  model.requested = true;
  lyricStatus('Loading…');
  if (!active) return;
  // Lyrics are asynchronous, with their own result in the playback state.
  try { await request(active, '/api/command', {action:'lyrics', id:track.id}); }
  catch (_) { if (lyrics === model) lyricStatus('Could not load lyrics.', true); }
 }
}
function pauseFollow() {
 if (!lyrics || !(lyrics.line >= 0)) return;
 lyrics.follow = false;
 $('lyrics-follow').hidden = false;
}
async function poll() {
 const active = session;
 if (!active || active.polling) return;
 active.polling = true;
 try {
  const state = await request(active, '/api/state');
  if (session !== active) return;
  const first = $('remote').hidden;
  latest = state;
  localStorage.setItem(pairingKey, active.token);
  $('pair').hidden = true;
  $('remote').hidden = $('dock').hidden = false;
  connection(true);
  renderPlayer();
  renderQueue(state.queue);
  renderLyrics(state);
  const detail = detailData();
  if (detail && state.detail?.id === detail.entry.id && state.detail.kind === detail.entry.kind) {
   detail.entry.art = state.detail.art;
   artwork($('detail-image'), detail.entry.art);
  }
  settleCommands(active, state);
  if (first && page === 'home') loadHome();
  if (first && page === 'library') loadLibrary();
 } catch (_) {
  if (session !== active) return;
  connection(false);
  if ($('remote').hidden) status('pair-status', 'Cannot connect. Check your Switch and Wi-Fi.');
  else renderPlayer();
 } finally { active.polling = false; }
}

$('pair').addEventListener('submit', async event => {
 event.preventDefault();
 if ($('connect').disabled) return;
 const code = $('code').value.trim();
 if (!/^[0-9]{6}$/.test(code)) { status('pair-status', 'Invalid pairing code.'); return; }
 session?.controller.abort();
 session = null;
 $('connect').disabled = true;
 status('pair-status', 'Loading…');
 try {
  const {token: pairedToken} = await request({controller:new AbortController()}, '/api/pair', {code});
  if (!/^[0-9a-f]{32}$/.test(pairedToken)) throw new Error('Invalid pairing response');
  $('code').value = '';
  session = makeSession(pairedToken);
  await poll();
 } catch (error) {
  status('pair-status', error.http === 401 ? 'Invalid pairing code.' : error.http === 429
   ? 'Too many attempts. Try again in 30 seconds.' : 'Cannot connect. Check your Switch and Wi-Fi.');
 } finally { $('connect').disabled = false; }
});
$('search').addEventListener('submit', event => { event.preventDefault(); runSearch($('query').value.trim()); });
$('query').addEventListener('input', () => { if (!$('query').value) runSearch(''); });
for (const name of tabs) $(name + '-tab').addEventListener('click', () => {
 openTab(name);
 if (name === 'search') $('query').focus({preventScroll:true});
});
$('home-session').addEventListener('click', openPlayer);
$('home-favorites').addEventListener('click', () => {
 if (libraryFilter !== 'favorites') {
  libraryFilter = 'favorites';
  chips('library-filters', ['favorites','playlist','album','artist'], libraryFilter, selectLibrary);
 }
 openTab('library');
});
$('home-retry').addEventListener('click', () => loadHome(true));
$('library-more').addEventListener('click', () => loadLibrary(true));
$('shuffle').addEventListener('click', () => replacePrompt(revision => send('shuffle', {revision},
 {pending:'Loading…', done:'Queue updated'})));
$('detail-back').addEventListener('click', () => { details.pop(); drawDetail(); });
$('detail-play').addEventListener('click', () => collection('play'));
$('detail-shuffle').addEventListener('click', () => collection('shuffle'));
$('detail-queue').addEventListener('click', () => menu(detailData().entry.title, [
 ['Play next', () => collection('next')], ['Add to queue', () => collection('append')]
]));
$('open-player').addEventListener('click', openPlayer);
$('player-close').addEventListener('click', () => $('player').close());
$('device').addEventListener('click', () => menu('Switch settings', [
 ...(!session?.online ? [['Try again', poll]] : []), ['Disconnect', () => disconnect()]
]));
for (const id of ['toggle','mini-toggle']) $(id).addEventListener('click', () => send('toggle'));
for (const id of ['next','mini-next']) $(id).addEventListener('click', () => send('next'));
$('previous').addEventListener('click', () => send('previous'));
$('favorite-track').addEventListener('click', async () => {
 const track = latest.current;
 if (!track) return;
 const state = await send(track.starred ? 'unstar' : 'star', {id:track.id},
  {done:track.starred ? 'Favorite removed' : 'Favorite saved'});
 if (!state) return;
 favorites = undefined;
 if (page === 'library' && libraryFilter === 'favorites') loadLibrary(false, true);
});
$('player-more').addEventListener('click', () => {
 const now = latest.current;
 const go = (kind, id) => () => { $('player').close(); openDetail({kind, id}); };
 menu('More playback actions', [
  ...(now?.albumId ? [['Go to album', go('album', now.albumId)]] : []),
  ...(now?.artistId ? [['Go to artist', go('artist', now.artistId)]] : []),
  ['Stop playback', () => send('stop')]
 ]);
});
$('seek').addEventListener('input', () => {
 seekingTrack ||= latest.current?.id;
 $('elapsed').textContent = clock(Number($('seek').value) / 1000);
});
$('seek').addEventListener('change', () => {
 const id = seekingTrack;
 seekingTrack = undefined;
 if (id === latest.current?.id && id && latest.seekable) send('seek', {id, position:Number($('seek').value)});
});
$('seek').addEventListener('pointercancel', () => { seekingTrack = undefined; });
$('open-lyrics').addEventListener('click', openLyrics);
$('lyrics-close').addEventListener('click', () => $('lyrics-panel').close());
$('lyrics-retry').addEventListener('click', () => renderLyrics(latest, true));
$('lyrics-lines').addEventListener('wheel', pauseFollow, {passive:true});
$('lyrics-lines').addEventListener('touchmove', pauseFollow, {passive:true});
$('lyrics-lines').addEventListener('keydown', event => {
 if (['ArrowDown','ArrowUp','PageDown','PageUp','Home','End',' '].includes(event.key)) pauseFollow();
});
$('lyrics-follow').addEventListener('click', () => { lyrics.follow = true; $('lyrics-follow').hidden = true; highlight(); });
$('queue-toggle').addEventListener('click', () => openQueue(true));
for (const id of ['player-queue','feedback-queue']) $(id).addEventListener('click', () => openQueue());
for (const id of ['queue-close','queue-scrim']) $(id).addEventListener('click', () => closeQueue());
$('queue-retry').addEventListener('click', () => renderQueue(latest.queue, true));
$('queue-undo').addEventListener('click', () => undoQueue());
$('feedback-undo').addEventListener('click', () => {
 if (feedbackUndoRevision !== undefined) undoQueue({revision:feedbackUndoRevision});
});
$('queue-clear').addEventListener('click', () => {
 const revision = latest.queue?.revision || 0;
 confirm('Clear upcoming', 'This keeps the current track and removes everything after it.', 'Clear upcoming',
  () => editQueue('queue_clear', {revision}, {done:'Queue updated', undo:true}));
});
$('queue-save').addEventListener('click', () => {
 const revision = latest.queue?.revision || 0;
 confirm('Save as playlist', 'Save the current queue in Navidrome.', 'Save', async name => {
  const state = await editQueue('queue_save', {name, revision}, {pending:'Loading…', done:'Playlist saved'});
  if (state) libraryCache.delete('playlist');
 }, true);
});
$('feedback-close').addEventListener('click', () => feedback(''));
$('menu-close').addEventListener('click', () => $('menu').close());
$('confirm-cancel').addEventListener('click', () => $('confirm').close());
$('confirm-form').addEventListener('submit', event => {
 event.preventDefault();
 const name = $('playlist-name').value.trim();
 if ($('playlist-name').required && !name) { $('playlist-name').focus(); return; }
 $('confirm').close();
 confirmAction?.(name);
});
docked.addEventListener('change', syncQueueMode);
document.addEventListener('keydown', event => {
 if ($('queue-panel').hidden || document.querySelector('dialog[open]')) return;
 if (event.key === 'Escape') { event.preventDefault(); closeQueue(); }
 if (event.key === 'Tab' && !docked.matches) {
  const focusable = Array.from($('queue-panel').querySelectorAll('button:enabled, summary')).filter(node => node.getClientRects().length);
  const first = focusable[0], last = focusable[focusable.length - 1];
  if (event.shiftKey && document.activeElement === first) { event.preventDefault(); last?.focus(); }
  else if (!event.shiftKey && document.activeElement === last) { event.preventDefault(); first?.focus(); }
 }
});
chips('search-filters', ['all','song','artist','album'], searchFilter, function select(kind) {
 searchFilter = kind;
 chips('search-filters', ['all','song','artist','album'], kind, select);
 renderSearch();
});
chips('library-filters', ['favorites','playlist','album','artist'], libraryFilter, selectLibrary);
drawRecentSearches();
window.addEventListener('online', poll);
window.addEventListener('focus', poll);
setInterval(poll, 800);
poll();

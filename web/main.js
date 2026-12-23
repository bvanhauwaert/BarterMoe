import { renderAuction, setupAuction } from './auction.js';
import { setupChat, showChat } from './chat.js';
import { marketChanged, setGoods, setupMarket } from './market.js';

const $ = (selector) => document.querySelector(selector);
const status = $('#status');
const form = $('#register');
const game = $('#game');
const build = $('#build');
const buildForm = $('#build-form');

async function api(path, body) {
  const response = await fetch(path, body === undefined ? {} : {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(body),
  });
  const result = await response.json();
  if (!response.ok) throw new Error(result.error);
  return result;
}

// Amounts arrive as strings, since they can be too big for a JavaScript number.
function formatAmount(digits) {
  if (digits.length <= 12) return BigInt(digits).toLocaleString('en-US');
  return `${digits[0]}.${digits.slice(1, 3)}e${digits.length - 1}`;
}

// One card per factory, kept between ticks so that an opened one stays open and
// its button can be tapped.
const cards = new Map();

function factoryCard(id) {
  const item = document.createElement('li');
  item.innerHTML = `
    <details>
      <summary><strong></strong><span></span></summary>
      <dl>
        <dt>Level</dt><dd class="level"></dd>
        <dt>Production</dt><dd class="rate"></dd>
        <dt>Next level costs</dt><dd class="cost"></dd>
      </dl>
      <label class="worker"><input type="checkbox"><span></span></label>
      <button type="button" class="upgrade">Upgrade</button>
      <button type="button" class="close">Close factory</button>
      <p role="alert"></p>
    </details>`;
  const button = item.querySelector('.upgrade');
  const close = item.querySelector('.close');
  const worker = item.querySelector('.worker input');
  worker.addEventListener('change', async () => {
    // Disabled meanwhile, so that a tick does not put the box back.
    worker.disabled = true;
    error.textContent = '';
    try {
      const { user } = await api('/api/factories/worker', { id, hired: worker.checked });
      worker.disabled = false;
      render(user);
    } catch (failure) {
      worker.disabled = false;
      worker.checked = !worker.checked;
      error.textContent = failure.message;
    }
  });
  const error = item.querySelector('p');
  button.addEventListener('click', async () => {
    button.disabled = true;
    error.textContent = '';
    try {
      const { user } = await api('/api/factories/upgrade', { id });
      render(user);
    } catch (failure) {
      button.disabled = false;
      error.textContent = failure.message;
    }
  });
  close.addEventListener('click', async () => {
    const name = item.querySelector('strong').textContent;
    if (!confirm(`Close your ${name}? You get the land back, but nothing else. `
      + 'A new one starts at level 1.')) return;
    close.disabled = true;
    error.textContent = '';
    try {
      const { user } = await api('/api/factories/close', { id });
      render(user);
    } catch (failure) {
      close.disabled = false;
      error.textContent = failure.message;
    }
  });
  return item;
}

function renderFactory(factory) {
  let item = cards.get(factory.id);
  if (!item) {
    item = factoryCard(factory.id);
    cards.set(factory.id, item);
    $('#factories').append(item);
  }
  const set = (selector, content) => {
    item.querySelector(selector).textContent = content;
  };
  set('strong', factory.name);
  set('summary span', `level ${factory.level}`);
  set('.level', factory.level);
  const { uses } = factory;
  set('.rate', `${formatAmount(factory.rate)} ${factory.produces} every 2 seconds`
    + (uses ? `, using ${uses.map(({ good, amount }) => `${formatAmount(amount)} ${good}`)
      .join(' and ')}` : ''));
  set('.cost', factory.cost
    .map(({ good, amount }) => `${formatAmount(amount)} ${good}`).join(', '));
  item.querySelector('.upgrade').disabled = !factory.canUpgrade;
  const worker = item.querySelector('.worker input');
  if (!worker.disabled) worker.checked = factory.worker;
  set('.worker span',
    `Hire a worker: 50% more for ${formatAmount(factory.wage)} ${factory.food} every 2 seconds`);
}

function render(user) {
  $('#player').textContent = user.name;
  $('#land').textContent = `${user.land / 10_000} ha`;
  $('#free-land').textContent = `${Math.max(user.freeLand, 0) / 10_000} ha`;
  $('#storage').textContent =
    `${formatAmount(user.storage.used)} of ${formatAmount(user.storage.capacity)}`;
  $('#warehouse-count').textContent = user.warehouses;
  $('#buy-warehouse').textContent = `Buy warehouse for ${formatAmount(user.warehousePrice)} gold`;
  $('#buy-warehouse').disabled = !user.canBuyWarehouse;
  $('#close-warehouse').hidden = user.warehouses === 0;
  build.hidden = !user.canBuild;
  // Closed ones first, then the rest.
  const ids = new Set(user.factories.map(({ id }) => id));
  for (const [id, item] of cards) {
    if (ids.has(id)) continue;
    item.remove();
    cards.delete(id);
  }
  user.factories.forEach(renderFactory);
  $('#no-factories').hidden = user.factories.length > 0;
  const owned = user.inventory.filter(({ amount }) => amount !== '0');
  $('#no-goods').hidden = owned.length > 0;
  $('#inventory').replaceChildren(...owned.map(({ good, amount }) => {
    const item = document.createElement('li');
    const name = document.createElement('span');
    name.textContent = good;
    const count = document.createElement('strong');
    count.textContent = formatAmount(amount);
    item.append(name, count);
    return item;
  }));
}

setupMarket({ api, formatAmount, render });
setupAuction({ api, formatAmount, render });
setupChat(api);

function showGame(user) {
  status.hidden = true;  // only of use before the game is shown
  form.hidden = true;
  game.hidden = false;
  render(user);
  connect();
}

function connect() {
  const protocol = location.protocol === 'https:' ? 'wss:' : 'ws:';
  const socket = new WebSocket(`${protocol}//${location.host}/ws`);

  socket.addEventListener('message', (event) => {
    const message = JSON.parse(event.data);
    if (message.type === 'chat') showChat(message.lines);
    if (message.type !== 'state') return;
    const { active, total } = message.players;
    $('#players').textContent = `(${active} ${active === 1 ? 'user' : 'users'} active out of ${total})`;

    render(message.user);
    if (message.goods) setGoods(message.goods);
    marketChanged(message.market);
    renderAuction(message.auction);
    // Only the first message lists these. Filling the box once keeps the choice.
    if (message.factoryTypes) {
      buildForm.elements.kind.replaceChildren(...message.factoryTypes.map(
        ({ kind, name, produces, consumes }) => new Option(
          `${name} (produces ${produces}${consumes ? ` from ${consumes.join(' and ')}` : ''})`, kind)));
    }
  });

  socket.addEventListener('close', () => {
    $('#playing').hidden = true;
    $('#offline').hidden = false;
  });
}

form.addEventListener('submit', async (event) => {
  event.preventDefault();
  const button = form.querySelector('button');
  button.disabled = true;
  status.textContent = 'One moment…';
  try {
    const { user } = await api('/api/register', Object.fromEntries(new FormData(form)));
    showGame(user);
  } catch (error) {
    status.textContent = error.message;
  } finally {
    button.disabled = false;
  }
});

buildForm.addEventListener('submit', async (event) => {
  event.preventDefault();
  const button = buildForm.querySelector('button');
  button.disabled = true;
  $('#build-error').textContent = '';
  try {
    const { user } = await api('/api/factories', Object.fromEntries(new FormData(buildForm)));
    render(user);
    build.open = false;
    button.disabled = false;
  } catch (error) {
    button.disabled = false;
    $('#build-error').textContent = error.message;
  }
});

// The two warehouse buttons. The server decides whether it can be done.
async function warehouse(path) {
  $('#warehouse-error').textContent = '';
  try {
    const { user } = await api(path, {});
    render(user);
  } catch (error) {
    $('#warehouse-error').textContent = error.message;
  }
}

$('#buy-warehouse').addEventListener('click', () => warehouse('/api/warehouses'));
$('#close-warehouse').addEventListener('click', () => {
  if (confirm('Close a warehouse? Goods that no longer fit are lost, and no gold is returned.')) {
    warehouse('/api/warehouses/close');
  }
});

try {
  const { user } = await api('/api/me');
  if (user) {
    showGame(user);
  } else {
    status.textContent = '';
    form.hidden = false;
  }
} catch {
  status.textContent = 'Cannot reach the server. Reload to try again.';
}

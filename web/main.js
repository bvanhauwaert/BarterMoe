import { refreshMarket, setGoods, setupMarket } from './market.js';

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

function render(user) {
  $('#land').textContent = `${user.land / 10_000} ha`;
  $('#free-land').textContent = `${Math.max(user.freeLand, 0) / 10_000} ha`;
  build.hidden = !user.canBuild;
  $('#factories').replaceChildren(...user.factories.map((factory) => {
    const item = document.createElement('li');
    const name = document.createElement('strong');
    name.textContent = factory.name;
    item.append(name, `produces ${factory.produces}`);
    return item;
  }));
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

function showGame(user) {
  form.hidden = true;
  game.hidden = false;
  render(user);
  connect();
}

function connect() {
  const protocol = location.protocol === 'https:' ? 'wss:' : 'ws:';
  const socket = new WebSocket(`${protocol}//${location.host}/ws`);
  status.textContent = 'Connecting…';

  socket.addEventListener('message', (event) => {
    const message = JSON.parse(event.data);
    if (message.type !== 'state') return;

    status.textContent = 'Connected';
    render(message.user);
    if (message.goods) setGoods(message.goods);
    refreshMarket();
    // Only the first message lists these. Filling the box once keeps the choice.
    if (message.factoryTypes) {
      buildForm.elements.kind.replaceChildren(...message.factoryTypes.map(
        ({ kind, name, produces }) => new Option(`${name} (produces ${produces})`, kind)));
    }
  });

  socket.addEventListener('close', () => {
    status.textContent = 'Disconnected. Reload to try again.';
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

// The barter panel: posting offers and watching the market.

const $ = (selector) => document.querySelector(selector);
const panel = $('#barter');
const form = $('#offer-form');
const ownOffer = $('#own-offer');
const error = $('#barter-error');
const notice = $('#barter-notice');

let tools = null;   // what main.js provides
let shown = '';     // the market as last drawn
let loading = false;
let stale = false;   // something changed while loading
let version = 0;     // of the market, as last heard from the server

export function setupMarket(provided) {
  tools = provided;
}

export function setGoods(goods) {
  const { giveGood, wantGood } = form.elements;
  if (giveGood.options.length) return;
  for (const select of [giveGood, wantGood]) {
    select.replaceChildren(...goods.map((good) => new Option(good, good)));
  }
  wantGood.selectedIndex = 1;
  labelAmounts();
}

// Names the chosen goods on the amount boxes.
function labelAmounts() {
  const { giveGood, wantGood } = form.elements;
  $('#give-label').textContent = `Amount of ${giveGood.value} to sell`;
  $('#want-label').textContent = `Amount of ${wantGood.value} wanted`;
}

function showForm(visible) {
  form.hidden = !visible;
  ownOffer.setAttribute('aria-expanded', String(visible));
}

function text(tag, content) {
  const element = document.createElement(tag);
  element.textContent = content;
  return element;
}

// Runs one trading request, then shows where things stand.
async function trade(path, body, button) {
  // The goods in the lists as the button was pressed: paid and received.
  const give = form.elements.giveGood.value;
  const want = form.elements.wantGood.value;
  button.disabled = true;
  error.textContent = '';
  notice.textContent = '';
  try {
    const { user, traded } = await tools.api(path, body);
    if (traded) {
      const what = path === '/api/offers' ? 'Matched' : 'Accepted';
      notice.textContent = `${what}: you gave ${tools.formatAmount(traded.paid)} ${give} `
        + `and got ${tools.formatAmount(traded.received)} ${want}.`;
    }
    tools.render(user);
    return true;
  } catch (failure) {
    error.textContent = failure.message;
    return false;
  } finally {
    button.disabled = false;
    await refreshMarket();
  }
}

function row(offer, action, path) {
  const amount = (value) => tools.formatAmount(value);
  const who = offer.mine ? 'You give' : `${offer.seller} gives`;
  const item = document.createElement('li');
  item.append(text('span',
    `${who} ${amount(offer.give)} ${offer.giveGood} for ${amount(offer.want)} ${offer.wantGood}`));
  if (action) {
    const button = text('button', action);
    button.type = 'button';
    button.addEventListener('click', () => trade(path, { id: offer.id }, button));
    item.append(button);
  }
  return item;
}

function list(selector, offers, action, path) {
  const element = $(selector);
  element.replaceChildren(...offers.map((offer) => row(offer, action, path)));
  if (!offers.length) element.append(text('li', 'None yet.'));
}

// The server numbers each change to the offers. Only a new number needs a fetch.
export function marketChanged(latest) {
  if (latest === version) return;
  version = latest;
  refreshMarket();
}

// Only redraws when something changed, so buttons stay put while being tapped.
export async function refreshMarket() {
  if (!panel.open) return;
  if (loading) {
    stale = true;
    return;
  }
  const { giveGood, wantGood } = form.elements;
  const query = new URLSearchParams({ sell: giveGood.value, buy: wantGood.value });
  loading = true;
  try {
    const market = await tools.api(`/api/market?${query}`);
    const next = `${query} ${JSON.stringify(market)}`;
    if (next === shown) return;
    shown = next;
    list('#accept-offers', market.accept, 'Accept', '/api/offers/accept');
    list('#my-offers', market.mine, 'Cancel', '/api/offers/cancel');
  } catch {
    // The connection status at the top of the page already says so.
  } finally {
    loading = false;
    if (stale) {
      stale = false;
      refreshMarket();
    }
  }
}

panel.addEventListener('toggle', refreshMarket);
for (const select of [form.elements.giveGood, form.elements.wantGood]) {
  select.addEventListener('change', () => {
    labelAmounts();
    error.textContent = '';
    notice.textContent = '';
    refreshMarket();
  });
}
ownOffer.addEventListener('click', () => showForm(form.hidden));

form.addEventListener('submit', async (event) => {
  event.preventDefault();
  const offer = Object.fromEntries(new FormData(form));
  if (await trade('/api/offers', offer, form.querySelector('button'))) {
    form.elements.give.value = '';
    form.elements.want.value = '';
    showForm(false);
  }
});

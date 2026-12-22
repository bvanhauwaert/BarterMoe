// The land auction panel.

const $ = (selector) => document.querySelector(selector);
const form = $('#bid-form');
const error = $('#bid-error');

let tools = null;  // what main.js provides

function clock(seconds) {
  const two = (value) => String(value).padStart(2, '0');
  return `${Math.floor(seconds / 3600)}:${two(Math.floor(seconds / 60) % 60)}:${two(seconds % 60)}`;
}

function row(group, own) {
  const item = document.createElement('li');
  const amount = (value) => tools.formatAmount(value);
  let content = `${group.hectares} ha${own ? ' (you)' : ''}: `;
  content += group.bid
    ? `${group.bidder} bids ${amount(group.bid)}${group.winning ? '' : ' (too low to win)'}`
    : 'no bids';
  if (group.last) content += `, last ${amount(group.last)}`;
  item.textContent = content;
  return item;
}

export function renderAuction(auction) {
  $('#auction-left').textContent = clock(auction.secondsLeft);
  $('#coffers').textContent = tools.formatAmount(auction.coffers);
  $('#least-bid').textContent = tools.formatAmount(auction.least);
  $('#your-bid').textContent = auction.yourBid
    ? `You have ${tools.formatAmount(auction.yourBid)} gold set aside.` : '';
  $('#bid-groups').replaceChildren(
    ...auction.groups.map((group) => row(group, group.hectares === auction.hectares)));
}

export function setupAuction(provided) {
  tools = provided;
  form.addEventListener('submit', async (event) => {
    event.preventDefault();
    const button = form.querySelector('button');
    button.disabled = true;
    error.textContent = '';
    try {
      const { user, auction } = await tools.api('/api/bids', Object.fromEntries(new FormData(form)));
      form.reset();
      tools.render(user);
      renderAuction(auction);
    } catch (failure) {
      error.textContent = failure.message;
    } finally {
      button.disabled = false;
    }
  });
}

// The land auction panel.

const $ = (selector) => document.querySelector(selector);
const form = $('#bid-form');
const error = $('#bid-error');

let tools = null;  // what main.js provides
let suggested = '';  // the amount last filled in

function clock(seconds) {
  const two = (value) => String(value).padStart(2, '0');
  return `${Math.floor(seconds / 3600)}:${two(Math.floor(seconds / 60) % 60)}:${two(seconds % 60)}`;
}

// Only the player's own group is shown: it is the one they bid against.
function bestBid(auction) {
  const group = auction.groups.find(({ hectares }) => hectares === auction.hectares);
  if (!group?.bid) return 'No bids yet';
  // Amounts in a group all differ, so this tells whose it is.
  const you = group.bid === auction.yourBid ? ' (you)' : '';
  // A smaller group may have bid more since.
  const low = group.winning ? '' : ' (too low to win)';
  return `Best bid by ${group.bidder}${you}: ${tools.formatAmount(group.bid)}${low}`;
}

// Fills in the least that can be bid, unless the player is busy with the box:
// an amount must not change under their fingers.
function suggest(least) {
  const input = form.elements.amount;
  if (document.activeElement === input) return;
  if (input.value !== '' && input.value !== suggested) return;
  input.value = least;
  suggested = least;
}

export function renderAuction(auction) {
  $('#auction-left').textContent = clock(auction.secondsLeft);
  $('#best-bid').textContent = bestBid(auction);
  $('#least-bid').textContent = tools.formatAmount(auction.least);
  suggest(auction.least);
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

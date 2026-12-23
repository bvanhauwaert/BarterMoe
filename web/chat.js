// The chat panel. The server keeps the last few lines and sends them all
// whenever one is added.

const $ = (selector) => document.querySelector(selector);
const form = $('#chat-form');
const error = $('#chat-error');
const button = form.querySelector('button');

// As long as the server makes a player wait between messages.
const cooldown = 3000;

export function showChat(lines) {
  const items = lines.map(({ name, text }) => {
    const item = document.createElement('li');
    const who = document.createElement('strong');
    who.textContent = name;
    // Text only: nothing a player types is ever read as HTML.
    item.append(who, `: ${text}`);
    return item;
  });
  $('#chat-lines').replaceChildren(...items);
}

export function setupChat(api) {
  form.addEventListener('submit', async (event) => {
    event.preventDefault();
    // Enter submits too, so the button alone does not hold anything back.
    if (button.disabled) return;
    button.disabled = true;
    error.textContent = '';
    const input = form.elements.text;
    const text = input.value;
    try {
      await api('/api/chat', { text });
      // Unless something new has been typed meanwhile.
      if (input.value === text) input.value = '';
      setTimeout(() => { button.disabled = false; }, cooldown);
    } catch (failure) {
      error.textContent = failure.message;
      button.disabled = false;
    }
  });
}

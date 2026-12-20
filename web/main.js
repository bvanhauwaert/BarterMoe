const status = document.querySelector('#status');
const goods = document.querySelector('#goods');

const protocol = location.protocol === 'https:' ? 'wss:' : 'ws:';
const socket = new WebSocket(`${protocol}//${location.host}/ws`);

socket.addEventListener('message', (event) => {
  const message = JSON.parse(event.data);
  if (message.type !== 'hello') return;

  status.textContent = 'Connected';
  goods.replaceChildren(...message.goods.map((name) => {
    const item = document.createElement('li');
    item.textContent = name;
    return item;
  }));
});

socket.addEventListener('close', () => {
  status.textContent = 'Disconnected. Reload to try again.';
});

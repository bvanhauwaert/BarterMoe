// Light or dark: as the device prefers, until the player picks one with the
// button. Loaded in the head, so that the page never flashes the wrong one.

{
  const device = matchMedia('(prefers-color-scheme: dark)');
  let button = null;

  // Storage can be switched off; the choice then lasts until the page is closed.
  let chosen = null;
  try {
    chosen = localStorage.getItem('theme');
  } catch {}

  const dark = () => (chosen ? chosen === 'dark' : device.matches);

  function apply() {
    document.documentElement.dataset.theme = dark() ? 'dark' : 'light';
    // Names what pressing it gives.
    if (button) button.textContent = dark() ? 'Light' : 'Dark';
  }

  apply();
  device.addEventListener('change', apply);
  addEventListener('DOMContentLoaded', () => {
    button = document.querySelector('#theme');
    button.addEventListener('click', () => {
      chosen = dark() ? 'light' : 'dark';
      try {
        localStorage.setItem('theme', chosen);
      } catch {}
      apply();
    });
    apply();
  });
}

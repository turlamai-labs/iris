// Headless checks for the region-select preview. Not product code.
// Usage: msedge --headless=new --screenshot=... --virtual-time-budget=1500
//        "file:///.../region-select.html#state=selected&theme=dark"
(() => {
  const q = new URLSearchParams(location.hash.slice(1));
  if (q.get('theme')) document.documentElement.dataset.theme = q.get('theme');
  if (q.get('state')) {
    const b = document.querySelector(`[data-state="${q.get('state')}"]`);
    if (b) b.click();
  }
})();

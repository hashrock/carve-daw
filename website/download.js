// The download pages (download.html, download-en.html). Without this script
// every button still works: it opens the latest release on GitHub.

// iPadOS calls itself a Mac; only the touch screen tells them apart.
const system = (() => {
  const ua = navigator.userAgent;
  if (/iPad/.test(ua)) return "ipad";
  if (/iPhone|Android|CrOS/.test(ua)) return null;
  if (/Macintosh/.test(ua)) return navigator.maxTouchPoints > 1 ? "ipad" : "mac";
  if (/Windows/.test(ua)) return "windows";
  if (/Linux/.test(ua)) return "linux";
  return null;
})();

const card = system && document.getElementById(system);
if (card) {
  card.classList.add("yours");
  card.parentElement.prepend(card);
}

// update.json is written when the site is deployed (scripts/update-feed.py),
// so the files' names and version need no edit here at each release.
fetch("update.json")
  .then((response) => (response.ok ? response.json() : null))
  .then((feed) => {
    if (!feed) return;
    for (const link of document.querySelectorAll("a[data-download]")) {
      const url = feed.downloads?.[link.dataset.download];
      if (url) link.href = url;
    }
    for (const place of document.querySelectorAll("[data-version]"))
      place.textContent = ` · ${place.dataset.version} ${feed.version}`;
  })
  .catch(() => {});

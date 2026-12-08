"""Exercise Verbruik → Dag → € with the built UI and a deterministic history response.

Start the web preview on localhost, then run this file with its dev.html URL and
a screenshot destination. Requires Playwright for Python and Chromium on PATH.
"""
from pathlib import Path
from shutil import which
import sys

from playwright.sync_api import sync_playwright

HISTORY_FIXTURE = """
(() => {
  const fetchPreview = window.fetch.bind(window);
  window.fetch = async (...args) => {
    const response = await fetchPreview(...args);
    const url = new URL(args[0].url || args[0], window.location.href);
    if (!url.pathname.endsWith("/energy/history") || url.searchParams.get("meta") === "1") return response;
    const dates = new Set();
    const lines = (await response.text()).split("\\n").map(line => {
      const fields = line.split("|");
      if (/^\\d+$/.test(fields[0]) || fields[0] === "@current") dates.add(fields[1]);
      if (fields[0] !== "@hour") return line;
      dates.add(fields[2]);
      const hour = Number(fields[3]);
      // 02:00 negative electricity, 04:00 measured zero, 05:00 unpriced.
      const power = hour === 2 ? -125 : hour === 4 || hour === 5 ? 0 : 30 + hour * 12;
      const gas = hour < 4 ? 50 : 0;
      const flags = hour === 5 ? 4 : hour < 4 ? 35 : 1;
      return [...fields.slice(0,11),0,power,gas,flags].join("|");
    });
    for (const date of dates) lines.push("@cost|42|" + date + "|7000000000000|300000000000|0|0|0|100000|35");
    return new Response(lines.join("\\n"), {headers: {"Content-Type": "text/plain"}});
  };
})();
"""


def run(url: str, screenshot: Path) -> None:
    mock = Path(__file__).resolve().parents[2] / "openquatt/web/js/mock-device.js"
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(executable_path=which("chromium"))
        page = browser.new_page(viewport={"width": 1280, "height": 1024}, locale="nl-NL")
        page.route("**/mock-device.js*", lambda route: route.fulfill(
            content_type="application/javascript", body=mock.read_text() + HISTORY_FIXTURE))
        page.goto(url)
        page.locator('[data-view-id="results"]:visible').first.click()
        page.locator('[data-energy-history-view="day"]').click()
        euros = page.locator('[data-energy-unit="eur"]')
        euros.click()
        bars = page.locator('[data-oq-energy-history-cost]')
        bars.first.wait_for()
        assert bars.count() == 24
        assert "0,125" in bars.nth(2).get_attribute("aria-label")
        assert "0,00" in bars.nth(4).get_attribute("aria-label")
        assert "–" in bars.nth(5).get_attribute("aria-label")
        panel = euros.locator("xpath=ancestor::section[1]")
        assert "geen betrouwbaar uur" in panel.inner_text()
        panel.screenshot(path=screenshot)
        page.locator('[data-energy-unit="kwh"]').click()
        bars.first.wait_for(state="detached")
        browser.close()


if __name__ == "__main__":
    run(sys.argv[1], Path(sys.argv[2]))

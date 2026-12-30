#!/usr/bin/env python3
from __future__ import annotations

from dataclasses import dataclass
from html import escape
from pathlib import Path, PurePosixPath
import json
import unicodedata
import posixpath
import re
import sys
from urllib.error import URLError
from urllib.request import urlopen


REPO_ROOT = Path(__file__).resolve().parent.parent
GITHUB_REPO_URL = "https://github.com/OpenQuatt/OpenQuatt"
COMPANION_REPO_URL = "https://github.com/OpenQuatt/home-assistant-openquatt"
COMPANION_RAW_URL = "https://raw.githubusercontent.com/OpenQuatt/home-assistant-openquatt/main"
SEARCH_ICON_HTML = (
    '<svg class="search-icon-svg" viewBox="0 0 24 24" focusable="false" aria-hidden="true">'
    '<circle cx="10.5" cy="10.5" r="6.5"></circle>'
    '<path d="M15.5 15.5 21 21"></path>'
    '</svg>'
)


@dataclass(frozen=True)
class Page:
    source: PurePosixPath
    output: PurePosixPath
    label: str
    kind: str
    summary: str
    remote_source: PurePosixPath | None = None


@dataclass(frozen=True)
class RenderedPage:
    page: Page
    lead: str
    body_html: str
    toc: list[tuple[int, str, str]]
    search_text: str


PAGES = [
    Page(PurePosixPath("README.md"), PurePosixPath("index.html"), "OpenQuatt", "Project", "Projectoverzicht, snelle start en hoofdroute."),
    Page(PurePosixPath("docs/q-edition.md"), PurePosixPath("q-edition.html"), "Heatpump Controller Q-edition aansluiten", "Aan de slag", "Doorlopende route voor aansluiten, netwerk instellen en Quick Start."),
    Page(PurePosixPath("docs/web-app.md"), PurePosixPath("web-app.html"), "Overzicht van de web-app", "Handleiding", "Quick Start, instellingen, updates, backup en beveiliging via openquatt.local."),
    Page(PurePosixPath("docs/web-app/quick-start.md"), PurePosixPath("web-app/quick-start.html"), "Eerste keer instellen", "Handleiding", "Eerste keer instellen in OpenQuatt."),
    Page(PurePosixPath("docs/web-app/leren.md"), PurePosixPath("web-app/leren.html"), "Leren", "Handleiding", "Meetvoortgang en het woningmodel in OpenQuatt."),
    Page(PurePosixPath("docs/web-app/instellingen.md"), PurePosixPath("web-app/instellingen.html"), "Instellingen aanpassen", "Handleiding", "Instellingen aanpassen in OpenQuatt."),
    Page(PurePosixPath("docs/web-app/bronnen.md"), PurePosixPath("web-app/bronnen.html"), "Bronnen en integraties", "Handleiding", "Bronnen en integraties in OpenQuatt."),
    Page(PurePosixPath("docs/web-app/bluetooth.md"), PurePosixPath("web-app/bluetooth.html"), "Bluetooth-sensoren", "Handleiding", "Ondersteunde sensoren, koppelen, kamertemperatuur en dauwpuntbewaking."),
    Page(PurePosixPath("docs/web-app/energie.md"), PurePosixPath("web-app/energie.html"), "Energie en resultaten", "Handleiding", "Energie en resultaten in OpenQuatt."),
    Page(PurePosixPath("docs/web-app/cic-historie.md"), PurePosixPath("web-app/cic-historie.html"), "CiC-historie overzetten", "Handleiding", "Dagtotalen uit Quatt Insights overzetten naar OpenQuatt."),
    Page(PurePosixPath("docs/web-app/diagnose.md"), PurePosixPath("web-app/diagnose.html"), "Diagnose en logboeken", "Handleiding", "Diagnose en logboeken in OpenQuatt."),
    Page(PurePosixPath("docs/web-app/onderhoud.md"), PurePosixPath("web-app/onderhoud.html"), "Updates en backups", "Handleiding", "Updates en backups in OpenQuatt."),
    Page(PurePosixPath("docs/web-app/privacy.md"), PurePosixPath("web-app/privacy.html"), "Gegevens delen en privacy", "Handleiding", "Kiezen welke gegevens je deelt en de keuze controleren."),
    Page(PurePosixPath("docs/gegevens-delen-technisch.md"), PurePosixPath("gegevens-delen-technisch.html"), "Gegevens delen: technische naslag", "Naslag", "Velden en verzendgedrag van gebruiksstatistieken."),
    Page(PurePosixPath("docs/koelen-technisch.md"), PurePosixPath("koelen-technisch.html"), "Koelen: technische werking", "Naslag", "Koelvoorwaarden, wachttijden en bronbewaking."),
    Page(PurePosixPath("docs/web-app/herstel.md"), PurePosixPath("web-app/herstel.html"), "Herstelpagina gebruiken", "Handleiding", "Herstelpagina gebruiken in OpenQuatt."),
    Page(PurePosixPath("docs/dagelijks/controleren.md"), PurePosixPath("dagelijks/controleren.html"), "Dagelijkse controle", "Handleiding", "Dagelijkse controle in OpenQuatt."),
    Page(PurePosixPath("docs/dagelijks/verwarmen.md"), PurePosixPath("dagelijks/verwarmen.html"), "Verwarmen en comfort", "Handleiding", "Verwarmen en comfort in OpenQuatt."),
    Page(PurePosixPath("docs/dagelijks/koelen.md"), PurePosixPath("dagelijks/koelen.html"), "Koelen", "Handleiding", "Koelen in OpenQuatt."),
    Page(PurePosixPath("docs/chill.md"), PurePosixPath("chill.html"), "Chill", "Handleiding", "Een Quatt Chill koppelen en laten samenwerken met OpenQuatt."),
    Page(PurePosixPath("docs/dashboard/README.md"), PurePosixPath("dashboard/index.html"), "OpenQuatt in Home Assistant", "Home Assistant", "Dashboards, packages en handleidingen voor OpenQuatt in Home Assistant."),
    Page(PurePosixPath("docs/dashboard/koppelen.md"), PurePosixPath("dashboard/koppelen.html"), "OpenQuatt koppelen", "Home Assistant", "ESPHome koppelen binnen 10 minuten, automatische API-beveiliging en koppelproblemen oplossen."),
    Page(PurePosixPath("docs/dashboard/installation.md"), PurePosixPath("dashboard/installeren.html"), "Dashboard installeren", "Home Assistant", "Kaarten installeren en het juiste Single- of Duo-dashboard importeren."),
    Page(PurePosixPath("docs/dashboard/dashboard.md"), PurePosixPath("dashboard/gebruiken.html"), "Dashboard gebruiken", "Home Assistant", "Een rustige dagelijkse route door het OpenQuatt-dashboard.", PurePosixPath("docs/dashboard.md")),
    Page(PurePosixPath("docs/dashboard/dynamic-sources.md"), PurePosixPath("dashboard/dynamische-bronnen.html"), "Dynamische bronnen", "Home Assistant", "Home Assistant-bronnen tijdens runtime koppelen aan OpenQuatt.", PurePosixPath("docs/dynamic-sources.md")),
    Page(PurePosixPath("docs/dashboard/cooling.md"), PurePosixPath("dashboard/koeling.html"), "Dynamische koelbronnen", "Home Assistant", "Dauwpuntbronnen uit Home Assistant gebruiken voor veilige koeling.", PurePosixPath("docs/cooling.md")),
    Page(PurePosixPath("docs/dashboardoverzicht.md"), PurePosixPath("dashboardoverzicht.html"), "Dashboard gebruiken", "Doorverwijzing", "Actuele dashboardhandleiding voor OpenQuatt in Home Assistant."),
    Page(PurePosixPath("docs/homey.md"), PurePosixPath("homey.html"), "OpenQuatt in Homey", "Handleiding", "Homey Pro koppelen, meekijken, automatiseren en OpenQuatt voeden met je eigen sensoren."),
    Page(PurePosixPath("docs/cloud.md"), PurePosixPath("cloud.html"), "OpenQuatt Cloud", "Handleiding", "Optioneel meekijken in de OpenQuatt-app en op cloud.openquatt.nl: aanzetten, koppelen, privacy en veiligheid."),
    Page(PurePosixPath("docs/verwarmen-en-koelen.md"), PurePosixPath("verwarmen-en-koelen.html"), "Verwarmen en koelen uitgelegd", "Uitleg", "Heldere uitleg van Power House, stooklijnregeling, koeling, Single en Duo."),
    Page(PurePosixPath("docs/mqtt.md"), PurePosixPath("mqtt.html"), "MQTT inputbronnen", "Docs", "Beperkte MQTT inputbronnen voor externe meetwaarden zoals koelingsdauwpunt."),
    Page(PurePosixPath("docs/crash-telemetry.md"), PurePosixPath("crash-telemetry.html"), "Crashtelemetrie", "Naslag", "Welke begrensde technische crashinformatie OpenQuatt met toestemming via MQTT verstuurt."),
    Page(PurePosixPath("docs/bodemplaatverwarming.md"), PurePosixPath("bodemplaatverwarming.html"), "Bodemplaatverwarming", "Naslag", "Regelmethoden, generatieverschillen en opgeslagen profielen per buitenunit."),
    Page(PurePosixPath("docs/defrost.md"), PurePosixPath("defrost.html"), "Ontdooien", "Naslag", "Ontdooimethoden, handmatig ontdooien en metingen per buitenunit."),
    Page(PurePosixPath("docs/api-input.md"), PurePosixPath("api-input.html"), "API inputbronnen", "Docs", "Lokale HTTP-endpoints voor externe bronwaarden en toestemmingssignalen."),
    Page(PurePosixPath("docs/problemen-oplossen.md"), PurePosixPath("problemen-oplossen.html"), "Problemen oplossen", "Handleiding", "Rustige diagnosevolgorde bij installatie- en regelproblemen."),
    Page(PurePosixPath("docs/power-house.md"), PurePosixPath("power-house.html"), "Power House", "Docs", "Uitleg van huismodel, comfortlogica en Single/Duo-gedrag."),
    Page(PurePosixPath("docs/water-temperature-control.md"), PurePosixPath("water-temperature-control.html"), "Water Temperature Control", "Docs", "Uitleg van stooklijn, PID en Single/Duo-gedrag in curve-modus."),
    Page(PurePosixPath("docs/regelgedrag-van-openquatt.md"), PurePosixPath("regelgedrag-van-openquatt.html"), "Regelgedrag van OpenQuatt", "Naslag", "Technische runtime-uitleg over systeemstanden, flowregeling en bronkeuze."),
    Page(PurePosixPath("docs/instellingen-en-meetwaarden.md"), PurePosixPath("instellingen-en-meetwaarden.html"), "Instellingen en meetwaarden", "Naslag", "Praktische naslag voor runtime- en compile-time instellingen."),
    Page(PurePosixPath("docs/hcq-io-overzicht.md"), PurePosixPath("hcq-io-overzicht.html"), "HCQ aansluitingen en technische I/O", "Naslag", "Aansluitingen, GPIO-koppeling en firmwarefuncties van de Heatpump Controller Q-edition."),
    Page(PurePosixPath("docs/handmatige-installatie.md"), PurePosixPath("handmatige-installatie.html"), "Handmatige installatie", "Naslag", "Fallbackroute voor handmatig flashen buiten de normale installer om."),
    Page(PurePosixPath("docs/diagnose-en-afstelling.md"), PurePosixPath("diagnose-en-afstelling.html"), "Problemen oplossen en afstellen", "Doorverwijzing", "Oude link naar de nieuwe probleemoplos-pagina."),
]

PAGE_BY_SOURCE = {page.source: page for page in PAGES}
SIDEBAR_GROUPS = [
    ("Aan de slag", "", [PurePosixPath("README.md"), PurePosixPath("docs/q-edition.md"), PurePosixPath("docs/web-app/quick-start.md")]),
    ("Dagelijks gebruik", "", [PurePosixPath("docs/dagelijks/controleren.md"), PurePosixPath("docs/dagelijks/verwarmen.md"), PurePosixPath("docs/dagelijks/koelen.md"), PurePosixPath("docs/chill.md")]),
    ("Web-app", "", [PurePosixPath("docs/web-app.md"), PurePosixPath("docs/web-app/instellingen.md"), PurePosixPath("docs/web-app/leren.md"), PurePosixPath("docs/web-app/bronnen.md"), PurePosixPath("docs/web-app/bluetooth.md"), PurePosixPath("docs/web-app/energie.md"), PurePosixPath("docs/web-app/cic-historie.md"), PurePosixPath("docs/web-app/privacy.md")]),
    ("Home Assistant", "", [PurePosixPath("docs/dashboard/README.md"), PurePosixPath("docs/dashboard/koppelen.md"), PurePosixPath("docs/dashboard/installation.md"), PurePosixPath("docs/dashboard/dashboard.md"), PurePosixPath("docs/dashboard/dynamic-sources.md"), PurePosixPath("docs/dashboard/cooling.md")]),
    ("Homey", "", [PurePosixPath("docs/homey.md")]),
    ("OpenQuatt Cloud", "", [PurePosixPath("docs/cloud.md")]),
    ("Onderhoud en problemen", "", [PurePosixPath("docs/problemen-oplossen.md"), PurePosixPath("docs/web-app/diagnose.md"), PurePosixPath("docs/web-app/onderhoud.md"), PurePosixPath("docs/web-app/herstel.md")]),
    ("Technische naslag", "", [PurePosixPath("docs/power-house.md"), PurePosixPath("docs/water-temperature-control.md"), PurePosixPath("docs/regelgedrag-van-openquatt.md"), PurePosixPath("docs/instellingen-en-meetwaarden.md"), PurePosixPath("docs/mqtt.md"), PurePosixPath("docs/api-input.md"), PurePosixPath("docs/crash-telemetry.md"), PurePosixPath("docs/bodemplaatverwarming.md"), PurePosixPath("docs/defrost.md"), PurePosixPath("docs/hcq-io-overzicht.md"), PurePosixPath("docs/handmatige-installatie.md"), PurePosixPath("docs/koelen-technisch.md"), PurePosixPath("docs/gegevens-delen-technisch.md")]),
]

HEADING_RE = re.compile(r"^(#{1,6})\s+(.*)$")
FENCE_RE = re.compile(r"^```([A-Za-z0-9_+-]*)\s*$")
TABLE_ALIGN_RE = re.compile(r"^\|\s*:?-{3,}:?\s*(\|\s*:?-{3,}:?\s*)+\|?\s*$")
UL_RE = re.compile(r"^(\s*)[-*]\s+(.*)$")
OL_RE = re.compile(r"^(\s*)(\d+)\.\s+(.*)$")
CALLOUT_LABELS = {
    "WARNING": "Waarschuwing",
    "NOTE": "Let op",
    "TIP": "Tip",
    "IMPORTANT": "Belangrijk",
}
CALLOUT_VARIANTS = {
    "WARNING": "warning",
    "NOTE": "note",
    "TIP": "tip",
    "IMPORTANT": "important",
}


def slugify(text: str, seen: dict[str, int]) -> str:
    normalized = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode("ascii")
    base = re.sub(r"[^a-z0-9]+", "-", normalized.lower()).strip("-") or "sectie"
    count = seen.get(base, 0) + 1
    seen[base] = count
    return base if count == 1 else f"{base}-{count}"


def strip_markdown(text: str) -> str:
    text = re.sub(r"`([^`]+)`", r"\1", text)
    text = re.sub(r"!\[([^\]]*)\]\(([^)]+)\)", r"\1", text)
    text = re.sub(r"\[([^\]]+)\]\(([^)]+)\)", r"\1", text)
    text = text.replace("**", "").replace("*", "")
    return text.strip()


def rel_url(from_output: PurePosixPath, to_output: PurePosixPath) -> str:
    return posixpath.relpath(str(to_output), start=str(from_output.parent))


def rewrite_href(source: PurePosixPath, current_output: PurePosixPath, href: str) -> str:
    if not href or href.startswith(("#", "http://", "https://", "mailto:")):
        return href

    target, hash_part = (href.split("#", 1) + [""])[:2]
    target_path = PurePosixPath(target)
    source_dir = source.parent
    resolved = (source_dir / target_path).as_posix()
    normalized = PurePosixPath(posixpath.normpath(resolved))

    if normalized in PAGE_BY_SOURCE:
        site_target = PAGE_BY_SOURCE[normalized].output
    elif normalized.suffix == ".md" and (REPO_ROOT / normalized).is_file():
        url = f"{GITHUB_REPO_URL}/blob/main/{normalized.as_posix()}"
        return f"{url}#{hash_part}" if hash_part else url
    elif normalized.parts and normalized.parts[0] == "docs":
        site_target = PurePosixPath(*normalized.parts[1:])
    else:
        return href

    url = rel_url(current_output, site_target)
    if hash_part:
        url = f"{url}#{hash_part}"
    return url


def render_inline(text: str, source: PurePosixPath, current_output: PurePosixPath) -> str:
    tokens: dict[str, str] = {}
    token_counter = 0

    def stash(rendered: str) -> str:
        nonlocal token_counter
        key = f"@@TOKEN{token_counter}@@"
        token_counter += 1
        tokens[key] = rendered
        return key

    def replace_code(match: re.Match[str]) -> str:
        return stash(f"<code>{escape(match.group(1))}</code>")

    def replace_image(match: re.Match[str]) -> str:
        alt, linked_href = match.group(1), match.group(2)
        url = rewrite_href(source, current_output, linked_href)
        return stash(f'<img src="{escape(url, quote=True)}" alt="{escape(alt)}" />')

    def replace_link(match: re.Match[str]) -> str:
        label, linked_href = match.group(1), match.group(2)
        url = rewrite_href(source, current_output, linked_href)
        new_tab = linked_href == "install/index.html#wifi-provision-panel"
        target = ' target="_blank" rel="noreferrer"' if new_tab else ""
        return stash(f'<a href="{escape(url, quote=True)}"{target}>{render_inline(label, source, current_output)}</a>')

    text = re.sub(r"`([^`]+)`", replace_code, text)
    text = re.sub(r"!\[([^\]]*)\]\(([^)]+)\)", replace_image, text)
    text = re.sub(r"\[([^\]]+)\]\(([^)]+)\)", replace_link, text)
    text = escape(text, quote=False)
    text = re.sub(r"\*\*([^*]+)\*\*", lambda match: f"<strong>{match.group(1)}</strong>", text)
    text = re.sub(r"(?<!\*)\*([^*]+)\*(?!\*)", lambda match: f"<em>{match.group(1)}</em>", text)
    for key in reversed(list(tokens)):
        text = text.replace(key, tokens[key])
    return text


def strip_list_indent(lines: list[str], indent: int) -> list[str]:
    stripped = []
    prefix = " " * indent
    for line in lines:
        stripped.append(line[len(prefix):] if line.startswith(prefix) else line.lstrip())
    return stripped


class MarkdownRenderer:
    def __init__(self, source: PurePosixPath, output: PurePosixPath) -> None:
        self.source = source
        self.output = output
        self.heading_ids: dict[str, int] = {}
        self.toc: list[tuple[int, str, str]] = []

    def render(self, text: str) -> tuple[str, str]:
        lines = text.splitlines()
        lead = ""
        if lines and lines[0].startswith("# "):
            lines = lines[1:]
        while lines and not lines[0].strip():
            lines = lines[1:]
        if lines and lines[0].lstrip().startswith("<img"):
            while lines and lines[0].strip():
                lines = lines[1:]
            while lines and not lines[0].strip():
                lines = lines[1:]
        if lines:
            para, consumed = self._extract_first_paragraph(lines)
            if para:
                lead = render_inline(" ".join(para), self.source, self.output)
                lines = lines[consumed:]
                while lines and not lines[0].strip():
                    lines = lines[1:]
        html = self._render_blocks(lines)
        return lead, html

    def _extract_first_paragraph(self, lines: list[str]) -> tuple[list[str], int]:
        collected: list[str] = []
        idx = 0
        while idx < len(lines):
            line = lines[idx]
            if not line.strip():
                break
            if any(
                (
                    HEADING_RE.match(line),
                    FENCE_RE.match(line),
                    UL_RE.match(line),
                    OL_RE.match(line),
                    line.lstrip().startswith(">"),
                    line.lstrip().startswith("|"),
                    line.lstrip().startswith("<"),
                )
            ):
                return [], 0
            collected.append(line.strip())
            idx += 1
        return collected, idx

    def _render_blocks(self, lines: list[str]) -> str:
        blocks: list[str] = []
        idx = 0
        while idx < len(lines):
            line = lines[idx]
            if not line.strip():
                idx += 1
                continue
            if line.lstrip().startswith("<"):
                idx += 1
                continue
            fence = FENCE_RE.match(line)
            if fence:
                lang = fence.group(1)
                idx += 1
                code_lines: list[str] = []
                while idx < len(lines) and not FENCE_RE.match(lines[idx]):
                    code_lines.append(lines[idx])
                    idx += 1
                if idx < len(lines):
                    idx += 1
                class_attr = f' class="language-{escape(lang, quote=True)}"' if lang else ""
                blocks.append(f"<pre><code{class_attr}>{escape(chr(10).join(code_lines))}</code></pre>")
                continue
            heading = HEADING_RE.match(line)
            if heading:
                level = len(heading.group(1))
                text = strip_markdown(heading.group(2))
                anchor = slugify(text, self.heading_ids)
                if level in (2, 3):
                    self.toc.append((level, text, anchor))
                blocks.append(f"<h{level} id=\"{anchor}\">{render_inline(heading.group(2), self.source, self.output)}</h{level}>")
                idx += 1
                continue
            if idx + 1 < len(lines) and line.lstrip().startswith("|") and TABLE_ALIGN_RE.match(lines[idx + 1]):
                rows = [row for row in line.split("|")[1:-1]]
                idx += 2
                body_rows: list[list[str]] = []
                while idx < len(lines) and lines[idx].lstrip().startswith("|"):
                    body_rows.append([cell for cell in lines[idx].split("|")[1:-1]])
                    idx += 1
                header_html = "".join(f"<th>{render_inline(cell.strip(), self.source, self.output)}</th>" for cell in rows)
                body_html = []
                for body_row in body_rows:
                    row_html = "".join(f"<td>{render_inline(cell.strip(), self.source, self.output)}</td>" for cell in body_row)
                    body_html.append(f"<tr>{row_html}</tr>")
                blocks.append(f"<table><thead><tr>{header_html}</tr></thead><tbody>{''.join(body_html)}</tbody></table>")
                continue
            if line.lstrip().startswith(">"):
                quote_lines: list[str] = []
                while idx < len(lines) and lines[idx].lstrip().startswith(">"):
                    quote_lines.append(lines[idx].lstrip()[1:].lstrip())
                    idx += 1
                if quote_lines and re.fullmatch(r"\[![A-Z]+\]", quote_lines[0]):
                    raw_label = quote_lines[0][2:-1]
                    label = CALLOUT_LABELS.get(raw_label, raw_label.title())
                    variant = CALLOUT_VARIANTS.get(raw_label, "note")
                    body = [ln for ln in quote_lines[1:] if ln.strip()]
                    inner = "".join(f"<p>{render_inline(' '.join(body), self.source, self.output)}</p>") if body else ""
                    blocks.append(f'<div class="callout callout-{variant}"><span class="callout-title">{escape(label)}</span>{inner}</div>')
                else:
                    inner = self._render_blocks(quote_lines)
                    blocks.append(f"<blockquote>{inner}</blockquote>")
                continue
            if UL_RE.match(line) or OL_RE.match(line):
                list_html, idx = self._render_list(lines, idx)
                blocks.append(list_html)
                continue
            para_lines = [line.strip()]
            idx += 1
            while idx < len(lines):
                next_line = lines[idx]
                if not next_line.strip():
                    break
                if any(
                    (
                        HEADING_RE.match(next_line),
                        FENCE_RE.match(next_line),
                        UL_RE.match(next_line),
                        OL_RE.match(next_line),
                        next_line.lstrip().startswith(">"),
                        next_line.lstrip().startswith("|"),
                        next_line.lstrip().startswith("<"),
                    )
                ):
                    break
                para_lines.append(next_line.strip())
                idx += 1
            blocks.append(f"<p>{render_inline(' '.join(para_lines), self.source, self.output)}</p>")
        return "\n".join(blocks)

    def _render_list(self, lines: list[str], start: int) -> tuple[str, int]:
        ordered = bool(OL_RE.match(lines[start]))
        match = OL_RE.match(lines[start]) if ordered else UL_RE.match(lines[start])
        assert match
        base_indent = len(match.group(1))
        tag = "ol" if ordered else "ul"
        items: list[str] = []
        idx = start
        while idx < len(lines):
            current = lines[idx]
            current_match = OL_RE.match(current) if ordered else UL_RE.match(current)
            if not current_match:
                break
            indent = len(current_match.group(1))
            if indent != base_indent:
                break
            first_text = current_match.group(3) if ordered else current_match.group(2)
            idx += 1
            child_lines: list[str] = []
            while idx < len(lines):
                upcoming = lines[idx]
                if not upcoming.strip():
                    lookahead = idx + 1
                    while lookahead < len(lines) and not lines[lookahead].strip():
                        lookahead += 1
                    if lookahead >= len(lines):
                        idx = lookahead
                        break
                    upcoming = lines[lookahead]
                    next_ol = OL_RE.match(upcoming)
                    next_ul = UL_RE.match(upcoming)
                    next_indent = len(next_ol.group(1)) if next_ol else len(next_ul.group(1)) if next_ul else None
                    plain_indent = len(upcoming) - len(upcoming.lstrip(" "))
                    if next_indent is not None and next_indent <= base_indent:
                        idx = lookahead
                        break
                    if next_indent is None and plain_indent <= base_indent:
                        idx = lookahead
                        break
                    child_lines.append("")
                    idx += 1
                    continue
                next_ol = OL_RE.match(upcoming)
                next_ul = UL_RE.match(upcoming)
                next_indent = len(next_ol.group(1)) if next_ol else len(next_ul.group(1)) if next_ul else None
                if next_indent is not None and next_indent == base_indent:
                    break
                if next_indent is not None and next_indent < base_indent:
                    break
                plain_indent = len(upcoming) - len(upcoming.lstrip(" "))
                if next_indent is None and plain_indent <= base_indent:
                    break
                child_lines.append(upcoming)
                idx += 1
            item_parts = [f"<p>{render_inline(first_text.strip(), self.source, self.output)}</p>"]
            if child_lines:
                nested = self._render_blocks(strip_list_indent(child_lines, base_indent + 2))
                if nested:
                    item_parts.append(nested)
            items.append(f"<li>{''.join(item_parts)}</li>")
        return f"<{tag}>{''.join(items)}</{tag}>", idx


def github_source_url(page: Page) -> str:
    if page.remote_source:
        return f"{COMPANION_REPO_URL}/blob/main/{page.remote_source.as_posix()}"
    return f"{GITHUB_REPO_URL}/blob/main/{page.source.as_posix()}"


def read_page_source(page: Page) -> str:
    if not page.remote_source:
        return (REPO_ROOT / page.source).read_text(encoding="utf-8")

    source_url = f"{COMPANION_RAW_URL}/{page.remote_source.as_posix()}"
    try:
        with urlopen(source_url, timeout=20) as response:
            return response.read().decode("utf-8")
    except (OSError, URLError, UnicodeDecodeError) as error:
        raise RuntimeError(f"Kan companion-documentatie niet ophalen: {source_url}") from error


def build_sidebar(current_page: Page) -> str:
    groups_html = []
    for index, (label, _description, sources) in enumerate(SIDEBAR_GROUPS):
        expanded = current_page.source in sources or index == 0
        items = []
        for source in sources:
            linked_page = PAGE_BY_SOURCE[source]
            href = rel_url(current_page.output, linked_page.output)
            current = " current" if current_page.source == source else ""
            sidebar_label = {
                "docs/q-edition.md": "Q-edition aansluiten",
                "docs/dashboard/README.md": "Overzicht",
                "docs/dashboard/dynamic-sources.md": "Eigen sensoren gebruiken",
                "docs/dashboard/cooling.md": "Koelbronnen gebruiken",
            }.get(source.as_posix(), linked_page.label)
            current_attr = ' aria-current="page"' if current else ""
            items.append(
                f"""
                <li>
                  <a class="sidebar-link{current}" href="{href}" data-sidebar-link{current_attr}>{escape(sidebar_label)}</a>
                </li>
                """
            )
        groups_html.append(
            f"""
            <section class="sidebar-section">
              <button class="sidebar-section-toggle" type="button" data-nav-toggle aria-expanded="{'true' if expanded else 'false'}" aria-controls="sidebar-group-{index}">
                <span class="sidebar-section-title">{escape(label)}</span>
                <span class="sidebar-section-chevron" aria-hidden="true"></span>
              </button>
              <div class="sidebar-section-panel" id="sidebar-group-{index}" data-nav-panel{' hidden' if not expanded else ''}>
                <ul class="nav-list">
                  {''.join(items)}
                </ul>
              </div>
            </section>
            """
        )
    return "".join(groups_html)


def build_toc(toc: list[tuple[int, str, str]]) -> str:
    if not toc:
        return """
        <div class="page-rail-inner">
          <p class="page-rail-title">Op deze pagina</p>
          <p class="page-rail-empty">Geen subsecties op deze pagina.</p>
        </div>
        """

    items = []
    for level, label, anchor in toc:
        indent_class = " toc-link-sub" if level == 3 else ""
        items.append(f'<li><a class="toc-link{indent_class}" href="#{anchor}" data-toc-link>{escape(label)}</a></li>')
    return f"""
    <div class="page-rail-inner">
      <p class="page-rail-title">Op deze pagina</p>
      <nav aria-label="Inhoudsopgave">
        <ul class="toc-list">
          {''.join(items)}
        </ul>
      </nav>
    </div>
    """


def render_template(rendered_page: RenderedPage, rendered_pages: list[RenderedPage]) -> str:
    page = rendered_page.page
    asset_prefix = "./" if page.output.parent == PurePosixPath(".") else "../" * len(page.output.parent.parts)
    install_href = rel_url(page.output, PurePosixPath("install/index.html"))
    q_edition_href = rel_url(page.output, PurePosixPath("q-edition.html"))
    route_href = f"{rel_url(page.output, PurePosixPath('index.html'))}#kies-je-route"
    search_index_href = rel_url(page.output, PurePosixPath("search-index.json"))
    version_href = rel_url(page.output, PurePosixPath("firmware/main/version.json"))
    body_class = f"page-{slugify(page.output.stem, {})}"

    legacy_links = '<a id="herstelpagina-gebruiken" hidden></a>' if page.source == PurePosixPath("docs/web-app/herstel.md") else ""
    if page.source == PurePosixPath("docs/web-app.md"):
        aliases = json.loads((REPO_ROOT / "docs/web-app-legacy-links.json").read_text(encoding="utf-8"))
        legacy_links = '<a id="herstelpagina-gebruiken" hidden></a>' if page.source == PurePosixPath("docs/web-app/herstel.md") else "".join(
            f'<a id="{escape(anchor)}" data-legacy-target="{escape(target)}" href="{escape(target)}" hidden></a>'
            for anchor, target in aliases.items() if anchor not in {entry[2] for entry in rendered_page.toc}
        )
    lead_html = f'<p class="doc-lead">{rendered_page.lead}</p>' if rendered_page.lead else ""
    doc_actions = ""
    if page.source == PurePosixPath("README.md"):
        doc_actions = f"""
          <div class="doc-actions" aria-label="Snel starten">
            <a class="doc-action doc-action-primary" href="#kies-je-route">Kies je route</a>
            <a class="doc-action" href="{q_edition_href}">Nieuwe HCQ aansluiten</a>
          </div>
        """
    elif page.source == PurePosixPath("docs/dashboard/README.md"):
        doc_actions = f"""
          <div class="doc-actions" aria-label="Home Assistant starten">
            <a class="doc-action doc-action-primary" href="{rel_url(page.output, PurePosixPath('dashboard/koppelen.html'))}">OpenQuatt koppelen</a>
            <a class="doc-action" href="{rel_url(page.output, PurePosixPath('dashboard/gebruiken.html'))}">Dashboard gebruiken</a>
          </div>
        """

    return f"""<!DOCTYPE html>
<html lang="nl">
  <head>
    <meta charset="utf-8" />
    <meta name="viewport" content="width=device-width, initial-scale=1" />
    <title>{escape(page.label)} | OpenQuatt</title>
    <meta name="description" content="{escape(page.summary)}" />
    <meta name="theme-color" content="#0F1724" />
    <link rel="icon" type="image/svg+xml" href="{asset_prefix}assets/brand/favicon.svg" />
    <link rel="apple-touch-icon" href="{asset_prefix}assets/brand/apple-touch-icon.png" />
    <meta property="og:title" content="{escape(page.label)} | OpenQuatt" />
    <meta property="og:description" content="{escape(page.summary)}" />
    <meta property="og:image" content="https://openquatt.github.io/OpenQuatt/assets/brand/openquatt-social-card-1280x640.png" />
    <meta name="twitter:card" content="summary_large_image" />
    <link rel="preconnect" href="https://fonts.googleapis.com" />
    <link rel="preconnect" href="https://fonts.gstatic.com" crossorigin />
    <link href="https://fonts.googleapis.com/css2?family=IBM+Plex+Mono:wght@400;500&family=Inter:wght@400;500;600;700;800&display=swap" rel="stylesheet" />
    <link rel="stylesheet" href="{asset_prefix}site.css" />
    <script defer src="{asset_prefix}site.js"></script>
  </head>
  <body class="{escape(body_class, quote=True)}" data-search-index-url="{search_index_href}" data-version-url="{version_href}">
    <a class="skip-link" href="#main-content">Ga naar de inhoud</a>
    <header class="site-header">
      <div class="site-header-inner">
        <div class="site-header-start">
          <button class="menu-toggle" type="button" data-sidebar-toggle aria-controls="docs-sidebar" aria-expanded="false">
            <span class="menu-toggle-bar"></span>
            <span class="menu-toggle-bar"></span>
            <span class="menu-toggle-bar"></span>
            <span class="sr-only">Open navigatie</span>
          </button>

          <a class="site-brand" href="{rel_url(page.output, PurePosixPath('index.html'))}">
            <img class="site-brand-logo" src="{asset_prefix}assets/brand/openquatt-logo-compact-dark.svg" alt="OpenQuatt" width="200" height="44" />
          </a>
        </div>

        <div class="site-header-actions">
          <button class="search-trigger" type="button" data-search-open aria-label="Zoeken" aria-haspopup="dialog" aria-expanded="false">
            <span class="search-input-icon" aria-hidden="true">{SEARCH_ICON_HTML}</span>
            <span class="search-trigger-label">Zoeken</span>
            <kbd aria-hidden="true">/</kbd>
          </button>
          <a class="header-link" href="{GITHUB_REPO_URL}">GitHub</a>
        </div>
      </div>
    </header>

    <div class="docs-shell">
      <div class="sidebar-backdrop" data-sidebar-backdrop></div>

      <aside class="docs-sidebar" id="docs-sidebar" data-sidebar>
        <div class="sidebar-inner">
          <section class="sidebar-overview">
            <p class="sidebar-kicker">OpenQuatt Docs</p>
            <p class="sidebar-copy">Een korte route voor installeren, begrijpen en rustig bijsturen.</p>
            <a class="sidebar-utility" href="{route_href}">Kies je route</a>
            <p class="docs-version" data-docs-version>Docs vanaf main</p>
          </section>
          {build_sidebar(page)}
        </div>
      </aside>

      <main class="docs-main" id="main-content" tabindex="-1">
        <section class="doc-header">
          <p class="doc-kicker">{escape(page.kind)}</p>
          <h1>{escape(page.label)}</h1>
          {lead_html}
          {doc_actions}

        </section>

        <article class="doc-content prose">
          {legacy_links}{rendered_page.body_html}
        </article>


      </main>

      <aside class="page-rail">
        {build_toc(rendered_page.toc)}
      </aside>
    </div>

    <div class="search-modal" data-search-modal hidden role="dialog" aria-modal="true" aria-labelledby="site-search-title">
      <button class="search-scrim" type="button" data-search-close tabindex="-1" aria-label="Zoeken sluiten"></button>
      <section class="search-panel">
        <header class="search-head">
          <div>
            <p class="search-kicker">OpenQuatt Docs</p>
            <h2 id="site-search-title">Zoeken in de documentatie</h2>
          </div>
          <button class="search-close" type="button" data-search-close aria-label="Zoeken sluiten">×</button>
        </header>
        <label class="search-input-wrap">
          <span class="search-input-icon" aria-hidden="true">{SEARCH_ICON_HTML}</span>
          <span class="sr-only">Zoekterm</span>
          <input type="search" data-search-input autocomplete="off" placeholder="Bijvoorbeeld: flow, Quick Start of firmware-update" />
        </label>
        <div class="search-results" data-search-results aria-live="polite"></div>
        <p class="search-foot"><span>Typ om alle handleidingen te doorzoeken.</span><span><kbd>Esc</kbd> sluit zoeken.</span></p>
      </section>
    </div>

  </body>
</html>
"""


def build_site(site_dir: Path) -> None:
    rendered_pages: list[RenderedPage] = []
    for page in PAGES:
        renderer = MarkdownRenderer(page.source, page.output)
        text = read_page_source(page)
        lead, body = renderer.render(text)
        search_text = " ".join(
            strip_markdown(line)
            for line in text.splitlines()
            if line.strip() and not line.lstrip().startswith(("```", "<img"))
        )
        rendered_pages.append(RenderedPage(page, lead, body, list(renderer.toc), search_text))

    for rendered_page in rendered_pages:
        html = render_template(rendered_page, rendered_pages)
        output_path = site_dir / rendered_page.page.output
        output_path.parent.mkdir(parents=True, exist_ok=True)
        output_path.write_text(html, encoding="utf-8")

    search_index = [
        {
            "title": rendered.page.label,
            "summary": rendered.page.summary,
            "kind": rendered.page.kind,
            "url": rendered.page.output.as_posix(),
            "headings": [label for _level, label, _anchor in rendered.toc],
            "text": rendered.search_text,
        }
        for rendered in rendered_pages
    ]
    (site_dir / "search-index.json").write_text(
        json.dumps(search_index, ensure_ascii=False, separators=(",", ":")) + "\n",
        encoding="utf-8",
    )


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print("Usage: build_pages_docs.py <site-dir>", file=sys.stderr)
        return 64
    site_dir = Path(argv[1]).resolve()
    if not site_dir.exists():
        print(f"Site directory does not exist: {site_dir}", file=sys.stderr)
        return 65
    build_site(site_dir)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))

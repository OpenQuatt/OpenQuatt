# Release notes

Use this shared format for GitHub, Tweakers and Discord. Compare the previous
stable tag with the frozen release SHA, not just dev's latest commit or PR titles.
Use a different baseline only when explicitly requested. Read the actual PRs,
important discussions and relevant diffs before making user-facing claims.

## Cover every OpenQuatt product

One announcement covers everything a user can update. For each stable firmware
release, check all four products for changes since the previous stable firmware
release, also when the request only mentions the firmware:

| Product | Where to look | Announce when |
| --- | --- | --- |
| OpenQuatt firmware | This repository, previous stable tag to release SHA | Release Build has published it |
| Chill | [OpenChill](https://github.com/OpenQuatt/OpenChill) releases, `docs/releases/` and unreleased commits on `main`; news about the board itself | The OpenChill release is published |
| Cloud | `OpenQuatt/Cloud`, commits on `main` | The change is deployed on cloud.openquatt.nl |
| App | `OpenQuatt/MobileApp`, version tags and their messages | The version is live in both the App Store and Google Play |

- Mention every product with user-facing changes. Leave out a product without
  them instead of writing that nothing changed, and record in the release report
  that it was checked.
- Compare with the previous announcement as well as the dates: pick up what was
  not live back then and do not repeat what was already announced.
- Verify availability at the source, not from a tag or merge. If something is
  finished but not live, ask the release owner whether to release it along, wait,
  or keep it for the next announcement.
- Unreleased OpenChill changes call for that same question. An OpenChill release
  follows its own `docs/releasing.md`. Publish it after the OpenQuatt release when
  it depends on it, and before posting the announcement.
- Say what a feature needs: minimum OpenQuatt, OpenChill or app version, a switch
  to enable, or an update order. Describe a feature that spans products once.
- Use the fixed headings **❄️ Chill** and **📱 App en cloud** in all three formats.
  Include the store links when the app is mentioned.
- The cloud and app repositories are private. Without access, ask the release
  owner for the changes instead of guessing or silently skipping them.

## Editorial checklist

- Write simple, concise Dutch. Group related firmware and UI work by user
  outcome; improvements to existing features are not new introductions.
- Follow the preceding release's thematic layout, not a mandatory New/Fixed
  taxonomy. Aim for 250-400 words on GitHub, Tweakers and Discord; essential
  upgrade warnings and the Chill, app and cloud sections may need more space. Patch notes are shorter.
- Put breaking changes, changed defaults, backup/recovery actions and data loss
  early. Mention longer updates or extra restarts when the candidate requires
  them; do not copy a one-time migration warning into every subsequent release.
- Explain practical effects, such as fewer stop/starts, without promising
  universal crash freedom, energy savings or hardware validation from a build.
- Keep review findings and test evidence in the release report. Do not hide a
  known user-relevant limitation behind an unqualified feature claim.
- Use **Beslislog**, **Systeemrecorder** and **Kp/Ki** consistently. Power House
  learning is for insight unless the actual release adds validated automatic
  application. Do not conflate learning with optional usage statistics.
- **OTB** means OpenTherm Boiler, the OT-master boiler control, not a bridge.
  Use **in ontwikkeling** where applicable; a narrow fix is not a general
  qualification of the implementation.
- Describe telemetry consent and identifiers accurately, not as anonymous if
  the same physical controller remains identifiable after a factory reset.
- No GitHub logo by default. Tweakers may use the established logo; verify its
  path exists in the release tree. A logo announcement is not recurring news.
- No recurring availability or hardware-support section. Mention hardware
  support only when it changes, derived from the release's target matrix. Q
  Single/Duo are currently active; Waveshare/Heatpump Listener remain on
  v0.50.0. That cutoff is not a new breaking change in each release.
- Use a real compare link. Draft release links are prospective until publication.

Save working files under `.tmp/releases/vX.Y.Z-{notes.md,tweakers.txt,discord.txt}`.
Keep drafts visibly marked until finalization and recheck all three against the
final release SHA. These ignored files are convenient working copies, not the
only durable record of a release decision.

## GitHub Markdown

Use a title, one-sentence introduction, any essential warning, then 3-5 short
thematic sections and the changelog. Retain the familiar thematic emoji headings.

```markdown
# OpenQuatt vX.Y.Z

[Korte samenvatting van deze release.]

> [!WARNING]
> [Alleen relevante updatewaarschuwingen en benodigde acties.]

## 🏠 [Belangrijkste thema]

[Korte toelichting op het praktische resultaat.]

## ❄️ Chill

- [Wijziging in OpenQuatt of OpenChill, met de benodigde versies.]

## 📱 App en cloud

- [Wijziging in de app of cloud, met de benodigde firmware.]

Download de app in de [App Store](https://apps.apple.com/nl/app/openquatt/id6845551711) of [Google Play](https://play.google.com/store/apps/details?id=nl.openquatt.app).

## 🔧 Kleinere verbeteringen

- [Gebruikersgerichte wijziging.]

---

**Volledige changelog:** [vBASE → vX.Y.Z](https://github.com/OpenQuatt/OpenQuatt/compare/vBASE...vX.Y.Z)
```

Apply final GitHub notes only after Release Build has published successfully;
do not create or prematurely publish its draft to attach the text.

## Tweakers UBB

Deliver raw UBB in `.txt`, not Markdown. Use closed `[h1]`, `[h2]`, `[h3]`,
`[b]` and `[url=...]` tags and `•` for concise items; do not invent list tags.

```text
[h1]OpenQuatt vX.Y.Z[/h1]

[img=600,132]https://raw.githubusercontent.com/OpenQuatt/OpenQuatt/vX.Y.Z/docs/assets/brand/openquatt-logo-horizontal-adaptive.svg[/img]

[Korte introductie.]

[b]Let op bij deze update:[/b] [Alleen relevante acties.]

[h2]🏠 [Belangrijkste thema][/h2]

[Korte toelichting.]

[h2]❄️ Chill[/h2]

• [Wijziging in OpenQuatt of OpenChill, met de benodigde versies.]

[h2]📱 App en cloud[/h2]

• [Wijziging in de app of cloud, met de benodigde firmware.]

Download de app in de [url=https://apps.apple.com/nl/app/openquatt/id6845551711]App Store[/url] of [url=https://play.google.com/store/apps/details?id=nl.openquatt.app]Google Play[/url].

[h2]🔧 Kleinere verbeteringen[/h2]

• [Wijziging.]

[url=https://github.com/OpenQuatt/OpenQuatt/releases/tag/vX.Y.Z][b]Release notes en download[/b][/url]
[url=https://github.com/OpenQuatt/OpenQuatt/compare/vBASE...vX.Y.Z]Volledige changelog: vBASE → vX.Y.Z[/url]
```

## Discord Markdown

Use the same content and thematic sections as Tweakers, converted to Discord
Markdown: a `##` title, introduction, essential warning, `###` sections with the
same emoji headings, `-` bullets, and the release and changelog links. No logo.

A Discord message holds at most 2000 characters. When the text is longer, split
it at a section heading into consecutive messages, marked in the working file
with a line `--- bericht 2 ---`. Keep the title, introduction and warning in the
first message and the links in the last.

```text
## OpenQuatt vX.Y.Z

[Korte introductie.]

**Let op bij deze update:** [Alleen relevante acties.]

### 🏠 [Belangrijkste thema]

- [Wijziging.]

### ❄️ Chill

- [Wijziging in OpenQuatt of OpenChill, met de benodigde versies.]

### 📱 App en cloud

- [Wijziging in de app of cloud, met de benodigde firmware.]

Download de app in de [App Store](<https://apps.apple.com/nl/app/openquatt/id6845551711>) of [Google Play](<https://play.google.com/store/apps/details?id=nl.openquatt.app>).

### 🔧 Kleinere verbeteringen

- [Wijziging.]

**Release notes en download:** https://github.com/OpenQuatt/OpenQuatt/releases/tag/vX.Y.Z
**Volledige changelog:** https://github.com/OpenQuatt/OpenQuatt/compare/vBASE...vX.Y.Z
```

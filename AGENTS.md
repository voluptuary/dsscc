# DS Style Card Companion — Agent Quickstart

## Repository purpose

This repository contains DS Style Card Companion, a Windows desktop app for preparing artwork for DS Style kernels on EZ-FLASH OMEGA and OMEGA Definitive Edition. It builds GBA thumbnail packs, finds artwork for other supported systems, scans SD card ROM trees for custom art, and converts Jagoomba Color ESV and GB/GBC SAV files. The app does not download or modify ROMs. See `DS Style User Guide.pdf` for user-facing workflows and `CHANGELOG.md` for release history.

## Start here

- Main application: `DS Style Thumbnail Scraper.py` (the filename is historical).
- Windows build recipe: `DS Style Thumbnail Scraper.spec` and `build.ps1`.
- Requirements: `requirements.txt` (PyInstaller is installed by `build.ps1`).
- Tests: `tests/`; run `python -m unittest discover -s tests -v` when the user asks to run tests or verify a change.
- Native C port (`native/`): tabled by owner decision; the Python app remains the shipped product. See `native/PORT_STATUS.md` for architecture, verification state, known divergences, and remaining work before resuming it.
- Release packaging: `.github/workflows/release.yml`. Pushing a `v*` tag builds the Windows executable on `windows-latest`, packages it with the source archive, and publishes the matching `CHANGELOG.md` section.
- Latest published release: https://github.com/voluptuary/dsscc/releases/latest
- Wine GUI verification (required by the bug fixing policy below): `docs/wine-verification.md`; automate it with `scripts/setup-wine-test-env.sh` then `scripts/wine-capture.sh`.

## Product and implementation rules

- Keep artwork matching scoped to the selected console. Local artwork packs are read-only; never rename, delete, or write into a user's source pack.
- Keep output paths and ROM filenames stable. Mirrored `IMGS`/`IMGS2` output preserves the ROM directory tree; legacy flat `CUSTOM` output remains available for compatibility.
- Preserve the app's cache-first and incremental scan behavior, image validation, and explicit provider fallback controls.
- Treat save conversion as data-sensitive: retain the app's confirmation and avoid overwriting existing saves or archives without explicit user intent.
- Keep UI work responsive for long scans/builds by following the existing worker/progress patterns.
- Preserve the exact product branding “DS Style Merkin's Mix” in the upper-right header subtitle.
- Keep user documentation and `CHANGELOG.md` aligned with behavior changes. Release notes use a `## vX.Y.Z - concise summary` heading followed by short, past-tense bullets; use the exact section for release notes.
- Build release executables on Windows using `build.ps1` or the Windows GitHub Actions workflow. A Linux PyInstaller build is not a Windows release artifact.
- Do not publish, push tags, or replace release assets unless the user explicitly asks. Inspect `git status` and existing tags/releases before release work.

## Bug fixing policy (mandatory)

Every bug fix must follow these three steps in order, and the final summary must report the outcome of each step:

1. **Verify the issue first.** Reproduce or otherwise confirm the reported defect (code inspection backed by a reproduction script, measurement, or GUI observation) *before* editing product code. State the confirmed root cause and the evidence; do not apply a speculative fix.
2. **Find and apply the fix.** Make the smallest change that addresses the verified root cause, preserving existing compatibility. Add or update focused regression coverage for the behavior change.
3. **Verify the fix both ways.**
   - *In code:* re-run the reproduction/verification check and the relevant tests (see Quickstart) and show they now pass.
   - *As a user in Wine:* run the actual application GUI under Wine, drive the affected workflow as a user would (e.g. import/open the affected item, switch to the affected tab), and inspect the rendered result (screenshot and/or pixel/geometry measurement). A Linux-only run or code reading alone does not count as Wine verification; if Wine verification is genuinely impossible in the environment, state that limitation explicitly instead of claiming it. Follow `docs/wine-verification.md` (scripts: `scripts/setup-wine-test-env.sh`, `scripts/wine-capture.sh`).

## Quickstart for repository tasks

1. Check `git status`, recent history, and the relevant source/tests before editing.
2. Make the smallest change that addresses the requested behavior and preserve existing compatibility.
3. Add or update focused regression coverage for behavior changes. Run tests when the user asks for test or verification results.
4. For release work, check the tag, workflow result, release notes, and downloadable assets. Confirm the app archive contains the Windows `.exe`; never substitute a Linux executable.
5. Summarize changed files, verification performed, and any remaining limitation clearly.

# Public language

This repository is the public side of the project.  Its first-party prose uses
descriptive stage names: **compile**, **link**, **probe**, **attach**, **scan**,
**join**, **data**, **throughput**.  The private working records may use round
and stage identifiers; the public documents must not.

## The rule

`README.md`, `README_zh.md` and `docs/**/*.md` are scanned by
`tools/build/check-public-language.py`.  It rejects:

- round/stage identifiers (`S1`-`S6`, `G0`-`G7`, `C0`, `T0`-`T6`, `E1`-`E7`),
- decision-record numbers (`ADR-123`),
- `Phase <n>`,
- the workshop words `lever`, `arm`, `face` and the Chinese equivalents used in
  the private records.

Excluded files: `docs/HISTORY.md`, `docs/ARCHIVE-ARMS.md` and
`docs/CONSOLE-EVIDENCE.md` are records of the private history and console
output; they may quote the old vocabulary and stage tags.

## Baseline

`tools/build/public-language-baseline.json` records occurrences that were
already in the tree when the gate was introduced.  The baseline is debt, not
permission: remove a hit and regenerate with
`tools/build/check-public-language.py --update`; never add one.

## Writing a new document

- Say what was measured, on which profile, with which command, and link the
  evidence the repository actually contains.  Numbers whose raw evidence lives
  outside the repository belong in the private records, not here.
- Name mechanisms as mechanisms: "the receive path stopped delivering" rather
  than a causal claim that has not been tested.
- Prefer a small table or a numbered procedure over prose for procedures.
- Keep every relative link inside the repository; `tools/check-doc-links.py`
  enforces it (a standalone clone must be readable on its own).
- Keep the English front page (`README.md`) and its Chinese mirror
  (`README_zh.md`) in sync: same sections, same numbers, same table.

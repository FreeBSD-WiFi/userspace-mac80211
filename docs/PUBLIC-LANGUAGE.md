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

`docs/PUBLIC-LANGUAGE.md` itself is excluded because it defines the rule.

## Baseline

`tools/build/public-language-baseline.json` records occurrences that were
already in the tree when the gate was introduced.  The baseline is debt, not
permission: remove a hit and regenerate with
`tools/build/check-public-language.py --update`; never add one.

## Writing a new document

- Say what was measured, with which command, and link the evidence the
  repository actually contains.  Numbers whose raw evidence lives outside the
  repository belong in private records, not here.
- Name mechanisms as mechanisms rather than making an unverified causal claim.
- Prefer a small table or a numbered procedure over prose for procedures.
- Keep every relative link inside the repository; `tools/check-doc-links.py`
  enforces it (a standalone clone must be readable on its own).
- Keep the English front page (`README.md`) and its Chinese mirror
  (`README_zh.md`) in sync: same sections, same numbers, same tables.

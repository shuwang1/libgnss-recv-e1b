# .qwen/skills/compare-consolidate/SKILL.md
---
name: compare-consolidate
description: Compare 2+ source files, extract shared logic into a library, update call sites. Do NOT rename library symbols.
---

# Steps
1. Read all specified files. Produce a hunk-by-hunk comparison table.
2. Identify duplicated functions, macros, and constants.
3. Extract shared code into the appropriate shared library. Use the library's native naming.
4. Update all consuming files to #include the new header and remove local copies.
5. Build ALL affected repos/submodules. Run full test suite.
6. Report what was moved, what was deduplicated, and test results.

# Edge Cases
- If a function differs only in a constant (e.g., GPS vs Galileo), parameterize it.
- If unsure whether code is truly duplicated, ask before merging.

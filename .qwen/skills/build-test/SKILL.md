# .qwen/skills/build-test/SKILL.md
---
name: build-test
description: Build the project with CMake and run all tests. Use before any commit.
---

# Steps
1. Run `cmake --build build --parallel 2>&1 | tail -20`. If errors, fix them before proceeding.
2. Run `ctest --test-dir build --output-on-failure`.
3. Report: total tests, passed, failed. If any fail, diagnose root cause.
4. Only report SUCCESS if zero build warnings and all tests pass.

# Edge Cases
- If build/ directory doesn't exist, run `cmake -B build` first.
- If a submodule's build is stale, rebuild it too.

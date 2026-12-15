# Advisor (Opus 5.5) report: MindBuddy session, 2026-12-10

## What the advisor is

`/advisor opus` connects a second, stronger reviewer model (Opus 5.5). It doesn't run any commands or edit any files. When it is called, it reads the whole conversation (your requests, every tool call and result, and the main agent's reasoning) and sends back advice. It is meant to be called before committing to an approach, when stuck, and before declaring work done.

## How it was used in this session

**It was called once, after all the work was already done.** It had no say in any of these:

| Work | Done by | Checked by the advisor? |
|---|---|---|
| Splitting the work across parallel agents | Main agent | No |
| Audio root-cause analysis | Audio subagent; main agent re-checked the pin swap | No |
| Board-port review, host tests, build | Board-review subagent | No |
| Persona prompt (US version) | Persona subagent | No |
| xiaozhi.me console walkthrough | Main agent | No |
| Philippines role prompt rewrite | Main agent | No |
| Board fixes (Kconfig order, AFE revert, diag flag, README, BOM removal, formatting) and rebuild | Main agent | No |
| Final review of the above | **Advisor** | Yes (this report) |

So none of the earlier decisions were advisor-reviewed. To get more out of it, call it before the plan is set, not only at the end.

## What the advisor found, and what was checked afterwards

1. **"Your AFE diagnostics only exist in a temp folder."** After the `git checkout` revert, the only copy of your roughly 100-line `afe_audio_engine.cc` diagnostics was a patch in the session scratchpad, which can be wiped.
   - *Checked:* the diagnostics are back in the working tree. Your current diff of `afe_audio_engine.cc` is byte-for-byte the saved patch, so presumably you re-applied it.
   - *Action taken:* copied the patch and the role prompt into this folder (`mindbuddy-notes/`) so they survive anyway.
2. **"The echo check suggested earlier no longer works."** The `AfeDiag VAD SPEECH start` log line was removed by the revert.
   - *Checked:* not true any more. With the patch re-applied, `AfeDiag` logging is active again.
   - Keep in mind: the AFE diagnostics in core code must be removed again (`git checkout -- main/audio/engines/afe_audio_engine.cc`) before the board is committed or sent upstream.
3. **"Check `mindbuddy-esp32-s3.cc` before saying the mic diagnostics are off."**
   - *Checked:* correct to flag. The file now has `#define MINDBUDDY_MIC_DIAG 1  // TEMPORARY: on for the display A/B noise test`. That's your change and it was left alone, but the comment above it still says "off by default".
   - Set it back to 0 before release.
4. **"The ST7789 display claim is based only on a backup filename."** The new config comment and README call the panel ST7789 because of `config.h.backup-st7789-portrait-working`, not because anyone confirmed it on the board.
   - *Status:* inferred, not verified. Confirm it on the hardware and correct the docs if needed.

## Verdict

- **Value this session:** low. That's because the advisor was called late, not because its advice was poor. Its four findings were relevant: one prevented possible loss of your code and one caught a stale claim. Two were already out of date because you had changed files in the meantime.
- **Cost:** one extra model call (roughly one more round of Opus reading the whole conversation).
- **Recommendation:** keep it on for multi-step firmware work like this. Have it called right after orientation (before the plan is set) and again before a commit.

## Files in this folder (untracked; do not commit)

- `afe-diag.patch`: your AFE diagnostics. Re-apply with `git apply mindbuddy-notes/afe-diag.patch` for bench testing only.
- `mindbuddy-role-prompt-ph.md`: the Philippines role prompt for the xiaozhi.me Configure page. Check the 1553 hotline number before you use it.
- `advisor-report.md`: this report.

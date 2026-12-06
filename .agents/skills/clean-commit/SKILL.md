---
name: clean-commit
description: Focused Git commits. Use when the user wants to isolate or split changes into commits, or draft a commit message for a selected diff.
---

# Clean Commit

Make one local commit per independently reviewable change.

1. **Inspect the worktree.** Read `git status --short`, `git diff`,
   `git diff --cached`, and the contents of relevant untracked files. Use the
   requested scope or the current task's changes. Account for each change in
   a proposed commit, the worktree, or the index. For a plan or message-only
   request, keep this step read-only and return the plan or draft from the
   selected diff.

2. **Verify the commit boundary.** Stage the selected paths, using
   `git add -p` for files with mixed hunks. Preserve the staged or unstaged
   state of deferred changes. If the index already contains unrelated hunks,
   isolate the index used to commit. Proceed when `git diff --cached --stat`
   and `git diff --cached` show exactly the selected changes.

3. **Commit the staged diff.** Write the message from that diff in the style
   of recent commits. Use an imperative subject naming the affected area and
   the concrete change. For a non-trivial change, explain the reason and any
   material impact in the body. Cite validation you ran. Add AI attribution
   trailers only when requested or required by the repository. Keep repository
   hooks enabled for `git commit`, retries, and amends. Correct in-scope hook
   failures, verify the staged diff, and retry. Confirm a successful commit
   matches the boundary, or report the remaining failure.

4. **Account for the result.** Repeat steps 2–3 for each remaining commit.
   Inspect `git status --short` and verify deferred changes are still staged
   or unstaged as recorded in step 1. Report each commit's SHA, subject, and
   scope, the changes left in the index or worktree, and any checks run.

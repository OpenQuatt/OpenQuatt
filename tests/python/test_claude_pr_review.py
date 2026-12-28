from __future__ import annotations

import json
import os
from pathlib import Path
import shlex
import shutil
import tempfile
import unittest

import yaml

from tests.support.process import run_process


ROOT = Path(__file__).resolve().parents[2]
JOBS = yaml.safe_load((ROOT / ".github/workflows/claude-pr-review.yml").read_text())["jobs"]
REVIEW = JOBS["review"]
PUBLISH = JOBS["publish"]
HEAD = "a" * 40
BASE = "b" * 40
PR = {"state": "open", "head": {"sha": HEAD}, "base": {"sha": BASE}}

# Exercise the workflow scripts without credentials, network or an actual PR.
STUBS = """
git() {
  [[ "$*" == "-C pr-head rev-parse --verify HEAD" ]] || return 1
  echo "$CHECKOUT"
}
gh() {
  case "$*" in
    "api repos/test/project/pulls/42") echo "$PR_DATA" ;;
    "api -H Accept: application/vnd.github.diff repos/test/project/compare/$BASE_SHA...$HEAD_SHA")
      echo "diff --git a/example b/example" ;;
    "api repos/test/project/pulls/42/reviews --method POST --input review.json --include --silent")
      if [[ -n "$REJECTION" ]]; then
        printf 'HTTP/2.0 %s\\r\\n\\r\\n' "$REJECTION"
        PR_DATA="$UPDATED_PR"
        return 1
      fi
      cp review.json posted.json ;;
    "api repos/test/project/pulls/42/reviews --method POST --input summary.json --silent")
      cp summary.json posted.json ;;
    *) return 1 ;;
  esac
}
"""


@unittest.skipUnless(shutil.which("jq"), "workflow shell tests require jq")
class ClaudeReviewTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root / "AGENTS.md").write_text("trusted rules")

    def run_step(self, step, *, pr=PR, checkout=HEAD, review=None, rejection="", updated_pr=PR):
        return run_process(
            ["bash", "-c", STUBS + step["run"]], cwd=self.root, timeout=10,
            capture_output=True, text=True,
            env={
                "PATH": os.environ["PATH"], "GITHUB_REPOSITORY": "test/project", "PR_NUMBER": "42",
                "GITHUB_OUTPUT": str(self.root / "output"), "CHECKOUT": checkout,
                "HEAD_SHA": HEAD, "BASE_SHA": BASE, "PR_DATA": json.dumps(pr),
                "REVIEW": json.dumps(review) if review is not None else "",
                "REJECTION": rejection, "UPDATED_PR": json.dumps(updated_pr),
            },
        )

    def test_only_publisher_can_write_and_it_has_no_checkout(self):
        self.assertEqual(REVIEW["permissions"], {"contents": "read", "pull-requests": "read"})
        self.assertEqual(PUBLISH["permissions"], {"pull-requests": "write"})
        self.assertEqual(PUBLISH["needs"], "review")
        self.assertFalse(any("uses" in s for s in PUBLISH["steps"]))
        settings = next(s["with"] for s in REVIEW["steps"] if s.get("id") == "claude")
        self.assertEqual(settings["allow_fork_prs"], "true")
        self.assertEqual(settings["restrict_untrusted_prs"], "true")
        self.assertEqual(settings["github_token"], "${{ secrets.GITHUB_TOKEN }}")
        self.assertIn("review-rules.md", settings["prompt"])
        self.assertIn("/blob/${{ steps.trusted.outputs.commit }}/AGENTS.md#L", settings["prompt"])
        args = shlex.split(settings["claude_args"])
        self.assertEqual(args[args.index("--max-turns") + 1], "60")
        self.assertEqual(args[args.index("--allowedTools") + 1], "Read,Grep,Glob")
        self.assertEqual(json.loads(args[args.index("--json-schema") + 1])["required"], ["summary", "comments"])

    def test_fork_and_internal_pr_use_base_repository_pull_ref_and_pinned_diff(self):
        trusted, source = [s["with"] for s in REVIEW["steps"] if "actions/checkout" in s.get("uses", "")]
        self.assertNotIn("ref", trusted)
        self.assertNotIn("repository", source)
        self.assertEqual(source["ref"], "refs/pull/${{ github.event.issue.number }}/head")
        self.assertEqual(source["path"], "pr-head")
        for options in (trusted, source):
            self.assertFalse(options["persist-credentials"])
        snapshot = next(s for s in REVIEW["steps"] if s.get("id") == "snapshot")
        for owner in ("test", "fork"):
            with self.subTest(owner=owner):
                pr = dict(PR, head={"sha": HEAD, "repo": {"full_name": owner + "/project"}})
                (self.root / "output").write_text("")
                result = self.run_step(snapshot, pr=pr)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual((self.root / "review-rules.md").read_text(), "trusted rules")
                self.assertTrue((self.root / "pr.diff").read_text().startswith("diff --git"))
                self.assertEqual((self.root / "output").read_text(), f"head={HEAD}\nbase={BASE}\n")
        for pr, checkout in ((PR, BASE), (dict(PR, state="closed"), HEAD), (dict(PR, base={}), HEAD)):
            self.assertNotEqual(self.run_step(snapshot, pr=pr, checkout=checkout).returncode, 0)

    def test_review_is_pinned_and_rechecked_before_posting(self):
        (step,) = PUBLISH["steps"]
        comment = {"path": "example", "body": "P1 test", "line": 7, "side": "RIGHT"}
        review = {"summary": "Resultaat", "event": "APPROVE", "commit_id": BASE, "comments": [comment]}
        posted = self.root / "posted.json"
        for pr in (dict(PR, state="closed"), dict(PR, head={"sha": BASE}), dict(PR, base={"sha": HEAD})):
            self.assertNotEqual(self.run_step(step, pr=pr, review=review).returncode, 0)
            self.assertFalse(posted.exists())
        for invalid in (
            None, {}, dict(review, summary=" "), dict(review, comments=None),
            dict(review, comments=[dict(comment, line=0)]), dict(review, comments=[dict(comment, side="wrong")]),
        ):
            self.assertNotEqual(self.run_step(step, review=invalid).returncode, 0)
            self.assertFalse(posted.exists())
        for comments in ([comment], []):
            result = self.run_step(step, review=dict(review, comments=comments))
            self.assertEqual(result.returncode, 0, result.stderr)
            payload = json.loads(posted.read_text())
            self.assertEqual(payload["event"], "COMMENT")
            self.assertEqual(payload["commit_id"], HEAD)
            self.assertIn(HEAD[:8], payload["body"])
            self.assertEqual(payload["comments"], comments)

    def test_rejected_inline_locations_keep_all_findings_in_one_pinned_review(self):
        comments = [
            {"path": "example", "line": 7, "side": "RIGHT", "body": "Geldige regel"},
            {"path": "deleted.txt", "line": 91, "side": "LEFT", "body": "Buiten de diff"},
        ]
        review = {"summary": "Twee bevindingen", "comments": comments}
        result = self.run_step(PUBLISH["steps"][0], review=review, rejection="422 Unprocessable Entity")
        self.assertEqual(result.returncode, 0, result.stderr)
        payload = json.loads((self.root / "posted.json").read_text())
        self.assertEqual(payload["event"], "COMMENT")
        self.assertEqual(payload["commit_id"], HEAD)
        self.assertFalse(payload["comments"])
        self.assertIn(review["summary"], payload["body"])
        for c in comments:
            self.assertIn(f"{c['path']}:{c['line']} ({c['side']})", payload["body"])
            self.assertIn(c["body"], payload["body"])

    def test_no_retry_after_pr_change_or_ambiguous_failure(self):
        review = {"summary": "Test", "comments": [{"path": "f", "line": 1, "side": "RIGHT", "body": "P2"}]}
        for failure, current, data in (
            ("422", dict(PR, head={"sha": BASE}), review),
            ("422", dict(PR, base={"sha": HEAD}), review),
            ("422", dict(PR, state="closed"), review),
            ("422", PR, dict(review, comments=[])),
            ("422 Too many requests\r\nRetry-After: 30", PR, review),
            ("403", PR, review), ("429", PR, review), ("502", PR, review),
        ):
            with self.subTest(failure=failure, current=current):
                result = self.run_step(PUBLISH["steps"][0], review=data, rejection=failure, updated_pr=current)
                self.assertNotEqual(result.returncode, 0)
                self.assertFalse((self.root / "posted.json").exists())

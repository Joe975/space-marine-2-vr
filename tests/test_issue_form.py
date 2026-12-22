"""The public repo's playtest feedback issue form: a shape GitHub accepts, and the export ships it.

In this development repo the form lives in release-docs/ and scripts/export_public.py writes it to
.github/ISSUE_TEMPLATE/feedback.yml; the public repo has only the exported copy and no exporter.
"""
import importlib.util
import re
import unittest
import unittest.mock
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TARGET = ".github/ISSUE_TEMPLATE/feedback.yml"
SOURCE = "release-docs/" + TARGET
FORM = ROOT / SOURCE if (ROOT / SOURCE).is_file() else ROOT / TARGET
EXPORTER = ROOT / "scripts" / "export_public.py"
TYPES = {"markdown", "input", "textarea", "dropdown", "checkboxes"}


def form_items(text):
    """Split the form body into (type, id, options) per item without a YAML parser."""
    body = text.split("\nbody:\n", 1)[1]
    items = []
    for chunk in re.split(r"(?m)^  - type: ", body)[1:]:
        kind = chunk.split("\n", 1)[0].strip()
        found = re.search(r"(?m)^    id: (\S+)$", chunk)
        options = re.search(r"(?ms)^      options:\n((?:        - .+\n?)+)", chunk)
        opts = re.findall(r"(?m)^        - (.+)$", options.group(1)) if options else []
        items.append((kind, found.group(1) if found else None, opts))
    return items


class IssueFormTests(unittest.TestCase):
    def setUp(self):
        self.text = FORM.read_text(encoding="utf-8").replace("\r\n", "\n")

    def test_top_level_keys(self):
        for key in ("name", "description", "body"):
            self.assertRegex(self.text, rf"(?m)^{key}:", key)
        self.assertNotIn("\t", self.text)
        self.assertIn("Space Marine 2 VR", self.text)

    def test_items_are_valid(self):
        items = form_items(self.text)
        self.assertGreater(len(items), 3)
        ids = [i for kind, i, _ in items if kind != "markdown"]
        self.assertNotIn(None, ids, "every field needs an id")
        self.assertEqual(len(ids), len(set(ids)), "ids must be unique")
        for kind, item_id, opts in items:
            self.assertIn(kind, TYPES)
            if item_id:
                self.assertRegex(item_id, r"^[A-Za-z0-9_-]+$")
            if kind == "dropdown":
                self.assertTrue(opts, item_id)
                self.assertEqual(len(opts), len(set(opts)), item_id)
                self.assertNotIn("None", opts, "GitHub reserves None")
                for opt in opts:  # an unquoted ": " or " #" would change what YAML reads
                    self.assertNotRegex(opt, r": | #", f"{item_id}: {opt}")

    def test_fields_players_need(self):
        options = {i: opts for _, i, opts in form_items(self.text)}
        self.assertIn("Valve Index", options["headset"])
        self.assertIn("Meta Quest with Steam Link", options["headset"])
        self.assertIn("Battle Barge (hub)", options["where"])
        self.assertIn("Make crash report", self.text)
        self.assertIn("personal details", self.text)
        self.assertNotRegex(self.text.lower(), r"ko-fi|sponsor|donat")

    @unittest.skipUnless(EXPORTER.is_file(), "the exporter stays in the development repo")
    def test_export_ships_form_unchanged(self):
        spec = importlib.util.spec_from_file_location("export_public", EXPORTER)
        export = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(export)
        self.assertIn(TARGET, export.PUBLIC_DOC_OVERRIDES)
        raw = {SOURCE: (ROOT / SOURCE).read_bytes()}
        with unittest.mock.patch.object(export, "PUBLIC_DOC_OVERRIDES", (TARGET,)):
            files = export.public_tree(raw)
        self.assertEqual(files, {TARGET: raw[SOURCE]})
        self.assertEqual(export.problems(files), [])


if __name__ == "__main__":
    unittest.main()

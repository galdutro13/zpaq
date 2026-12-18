import random

from support.case import ArchiveCase, DATE, STAMP


class Index(ArchiveCase):
    def test_replace_delete_and_restore_long_keys(self):
        # Long keys and many references exercise both moved strings and vectors.
        filename = "index-entry-" + "a" * 64
        before = random.Random(715).randbytes(256 * 1024)
        after = before[8192:] + b"updated"
        path = self.put(filename, before)
        self.put("other")
        self.call("a", "arc", filename, "other", "-m00", "-fragment", "0", "-until", DATE)
        self.put(filename, after, STAMP + 2, 0o600)
        self.call("a", "arc", filename, "-m00", "-fragment", "0", "-until", "2020-01-03")
        path.unlink()
        self.call("a", "arc", filename, "other", "-until", "2020-01-04")
        self.call("x", "arc", "-to", "latest")
        self.assertFalse((self.root / "latest" / filename).exists())
        self.assert_file("latest/other", b"first\n")
        self.call("x", "arc", "-all", "-to", "history")
        self.assert_file("history/0001/" + filename, before)
        self.assert_file("history/0002/" + filename, after, STAMP + 2, 0o600)
        self.assertFalse((self.root / "history/0003" / filename).exists())

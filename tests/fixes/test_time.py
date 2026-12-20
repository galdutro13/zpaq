import datetime
from support.case import ArchiveCase


class Dates(ArchiveCase):
    def test_future_modification_times(self):
        for text in ("1969-12-31 23:59:59", "1970-01-01 00:00:00",
                     "2038-01-19 03:14:07", "2038-01-19 03:14:08",
                     "2040-01-01 00:00:00", "2100-03-01 00:00:00"):
            with self.subTest(text=text):
                n = int(datetime.datetime.fromisoformat(text).replace(tzinfo=datetime.timezone.utc).timestamp())
                filename = "file" + str(n)
                path = self.put(filename, text.encode(), n)
                if int(path.stat().st_mtime) != n:
                    continue  # the filesystem cannot represent this timestamp
                self.call("a", "history", filename, "-m00")
                self.assertIn(text.encode(), self.call("l", "history").stdout)
                self.call("x", "history", filename, "-to", "out/" + filename)
                self.assert_file("out/" + filename, text.encode(), n)

    def test_chronology(self):
        for i, date in enumerate(("2040-01-01 00:00:00", "2100-02-28 23:59:59")):
            archive = f"arc{i}"
            self.put("f", b"old")
            self.call("a", archive, "f", "-until", date)
            self.put("f", b"newer")
            self.call("a", archive, "f", "-until", date)
            next_second = datetime.datetime.fromisoformat(date) + datetime.timedelta(seconds=1)
            self.assertIn(str(next_second).encode(), self.call("l", archive, "-all").stdout)
            self.call("x", archive, "-to", archive, "-until", date)
            self.assert_file(archive + "/f", b"old")

    def test_calendar(self):
        self.put("f")
        self.call("a", "arc", "f", "-until", "2024-02-29", "12:34:56")
        before = self.snapshot()
        for value in ("2025-02-29", "2025-13-33", "2025-01-01 25:61:63", "2100-02-29",
                      "2024-00-01", "2024-01-00", "2024-04-31", "2024-01-01 01:60:00",
                      "2024-01-01 00:00:60", "2024-02-28 24:00:00"):
            with self.subTest(value=value):
                self.call("a", "arc", "f", "-until", value, code=1)
                self.assertEqual(before, self.snapshot())

    def test_last_representable_version(self):
        self.put("first")
        self.put("second")
        self.call("a", "arc", "first", "-until", "2999-12-31")
        before = self.snapshot()
        self.call("a", "arc", "second", "-until", "2999-12-31", code=2)
        self.assertEqual(before, self.snapshot())
        self.call("x", "arc", "-test")

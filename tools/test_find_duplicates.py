"""Regression tests for the advisory duplicate scanner. Run with Python 3."""
from pathlib import Path
import runpy
import tempfile
import unittest

scan = runpy.run_path(str(Path(__file__).with_name("find-duplicates.py")))["scan"]


class DuplicateScan(unittest.TestCase):
    def matches(self, source, math=True):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "sample.cpp"
            path.write_text(source, encoding="utf-8")
            return list(scan([path], 2, math))

    def test_operand_reuse_and_order(self):
        groups = self.matches("""/* comment
            return x*y+x*z; */
            return a*b + a*c; // same as next
            return x*y+x*z;
            return x*x+y*z;
            return x*y-x*z;
        """)
        self.assertEqual(len(groups), 1)
        self.assertEqual([hit[1] for hit in groups[0][1]], [3, 4])

    def test_preserves_constant_and_function(self):
        self.assertFalse(self.matches("""return sqrt(x*x + y*y + 1);
            return sqrt(a*a + b*b + 2);
            return log(x*x + y*y + 1);
        """))

    def test_merge_windows(self):
        groups = self.matches("""foo(x);
            bar(y);
            baz(z);
            foo( x );
            bar(y); // other
            baz(z);
        """, math=False)
        self.assertEqual(len(groups), 1)
        self.assertEqual(groups[0][0], 3)


if __name__ == "__main__":
    unittest.main()

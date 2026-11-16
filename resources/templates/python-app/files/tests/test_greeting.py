import unittest

{{#if layout=Script}}
from main import greeting
{{/if}}
{{#if layout=Package}}
from {{nameId}} import greeting
{{/if}}


class GreetingTest(unittest.TestCase):
    def test_greets_by_name(self):
        self.assertEqual(greeting("Python"), "Hello, Python!")


if __name__ == "__main__":
    unittest.main()

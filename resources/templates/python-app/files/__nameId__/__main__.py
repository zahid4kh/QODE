"""Entry point: press F5 in QODE, or run python -m {{nameId}}."""

import sys

from {{nameId}} import greeting


def main() -> int:
    name = sys.argv[1] if len(sys.argv) > 1 else "world"
    print(greeting(name))
    return 0


if __name__ == "__main__":
    sys.exit(main())

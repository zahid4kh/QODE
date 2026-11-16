"""{{name}}: press F5 in QODE, or run python main.py."""

import sys


def greeting(name: str) -> str:
    return f"Hello, {name}!"


def main() -> int:
    name = sys.argv[1] if len(sys.argv) > 1 else "world"
    print(greeting(name))
    return 0


if __name__ == "__main__":
    sys.exit(main())

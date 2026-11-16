# {{name}}

## Run

Press **F5** in QODE, or from the project folder:

```sh
{{#if layout=Script}}
{{#if venv}}
{{venvPython}} main.py
{{/if}}
{{#if !venv}}
{{pythonCommand}} main.py
{{/if}}
{{/if}}
{{#if layout=Package}}
{{#if venv}}
{{venvPython}} -m {{nameId}}
{{/if}}
{{#if !venv}}
{{pythonCommand}} -m {{nameId}}
{{/if}}
{{/if}}
```
{{#if venv}}

## Packages

The project's packages live in `.venv`. Add them with the **Python Packages** button next to Run (it uses uv when it
is installed, else pip), or in QODE's terminal, which activates `.venv` for you:

```sh
{{#if layout=Script}}
pip install requests
pip install -r requirements.txt
{{/if}}
{{#if layout=Package}}
pip install -e .
{{/if}}
```

A `.venv` made by uv has no pip of its own: put `uv` in front (`uv pip install requests`).
{{#if layout=Package}}

List the packages the project needs under `dependencies` in `pyproject.toml`. `pip install -e .` installs them and
the `{{nameId}}` command.
{{/if}}
{{/if}}
{{#if tests}}

## Tests

```sh
python -m unittest
```

pytest finds and runs the same tests.
{{/if}}

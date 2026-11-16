# {{name}}

## Run

Press **F5** in QODE (Run > Run Configuration lists the other cargo commands), or from the project folder:

```sh
{{#if kind=Application}}
cargo run
cargo run --release
{{/if}}
{{#if kind=Library}}
cargo test
cargo run --example demo
{{/if}}
```

## Dependencies

Add crates with `cargo add <name>` (for example `cargo add serde --features derive`); Cargo downloads and builds them
on the next build.

## Checks

```sh
cargo check
cargo clippy
cargo fmt
```

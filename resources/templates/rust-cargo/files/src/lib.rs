//! {{name}}.

/// The greeting for `name`.
///
/// ```
/// assert_eq!({{nameId}}::greeting("Rust"), "Hello, Rust!");
/// ```
pub fn greeting(name: &str) -> String {
    format!("Hello, {name}!")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn greets_by_name() {
        assert_eq!(greeting("Rust"), "Hello, Rust!");
    }
}

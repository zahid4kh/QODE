use std::env;

fn main() {
    let name = env::args().nth(1).unwrap_or_else(|| String::from("world"));
    println!("{}", greeting(&name));
}

fn greeting(name: &str) -> String {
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

//! Integration tests use the crate from outside, like any other program would.

#[test]
fn greeting_is_public() {
    assert_eq!({{nameId}}::greeting("world"), "Hello, world!");
}

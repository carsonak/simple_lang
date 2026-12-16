//! Reads the JSON file on the command line three times.
use serde_json::Value;

fn main() {
    let path = std::env::args().nth(1).unwrap_or("data.json".to_string());
    let text = std::fs::read_to_string(path).unwrap();
    for _ in 0..3 {
        let value: Value = serde_json::from_str(&text).unwrap();
        println!("{}", value.as_array().unwrap().len());
    }
}

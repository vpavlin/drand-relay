// tlvec enc <round> <msg>        -> armored tlock ciphertext (quicknet) on stdout
// tlvec dec <sighex> < armored   -> plaintext on stdout
use std::io::{Read, Write};
const CHAIN: &str = "52db9ba70e0cc0f6eaf7803dd07447a1f5477735fd3f661792ba94600c84e971";
const PK: &str = "83cf0f2896adee7eb8b5f01fcad3912212c437e0073e911fb90022d3e760183c8c4b450b6a0a6c3ac6a5776a2d1064510d1fec758c921cc22b0e17e63aaf4bcb5ed66304de9cf809bd274ca73bab4af5a6e9c76a4bc09e76eae8991ef5ece45a";
fn main() {
    let a: Vec<String> = std::env::args().collect();
    let hash = hex::decode(CHAIN).unwrap();
    match a[1].as_str() {
        "enc" => {
            let round: u64 = a[2].parse().unwrap();
            let mut out = vec![];
            {
                let mut w = tlock_age::armor::ArmoredWriter::wrap_output(&mut out).unwrap();
                tlock_age::encrypt(&mut w, a[3].as_bytes(), &hash, &hex::decode(PK).unwrap(), round).unwrap();
                w.finish().unwrap();
            }
            std::io::stdout().write_all(&out).unwrap();
        }
        "dec" => {
            let mut input = vec![];
            std::io::stdin().read_to_end(&mut input).unwrap();
            let mut out = vec![];
            tlock_age::decrypt(&mut out, input.as_slice(), &hash, &hex::decode(&a[2]).unwrap()).unwrap();
            std::io::stdout().write_all(&out).unwrap();
        }
        _ => panic!("enc|dec"),
    }
}

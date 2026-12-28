// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
// If a copy of the MPL was not distributed with this file, You can obtain one at
// https://mozilla.org/MPL/2.0/.

// Recovers a KiriKiri Z title's Hx parameters from its own executable, for a game GARbro's
// database doesn't have. The executable is read as data, never run. shiori_hx.cpp does the
// decrypting, exactly as with GARbro's parameters; nothing is kept here or written anywhere.

mod recovery;

use flate2::read::ZlibDecoder;
use recovery::{hchacha20, Index, Recovered};
use std::ffi::{c_char, CStr};
use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::Path;

/// The largest executable, directory or index read.
const LIMIT: u64 = 32 << 20;

/// The parameters as shiori_hx.cpp and cx_decrypt.cpp take them (GARbro's conventions).
/// HxGameKeys in shiori_hx_link.cpp has the same layout.
#[repr(C)]
pub struct Keys {
    mask: u32,
    offset: u32,
    prolog_order: [u8; 3],
    odd_order: [u8; 6],
    even_order: [u8; 8],
    random_type: u8,
    filter_key: u64,
    control: [u32; 1024],
    index: [IndexKey; 2],
}

#[repr(C)]
struct IndexKey {
    key: [u8; 32],
    nonce: [u8; 16],
}

const _: () = assert!(size_of::<Keys>() == 4232);

impl Keys {
    fn new(found: &Recovered) -> Self {
        let p = &found.params;
        Self {
            mask: u16::from_le_bytes([p[18], p[19]]).into(),
            offset: u16::from_le_bytes([p[20], p[21]]).into(),
            // PARAMS gives the number that picks each operation; GARbro's orders give the
            // operation each number picks, in its own numbering (the switches in
            // cx_decrypt.cpp), listed here in PARAMS' order.
            prolog_order: order(&p[14..17], [0, 1, 2]),
            odd_order: order(&p[8..14], [2, 5, 3, 4, 1, 0]),
            even_order: order(&p[..8], [0, 2, 3, 1, 5, 6, 7, 4]),
            random_type: p[17] >> 7,
            filter_key: found.filter_key,
            // GARbro's control block is the table's complement.
            control: found.table.map(|word| !word),
            index: found.nonces.map(|nonce| {
                let mut tail = [0; 16];
                tail[..8].copy_from_slice(&nonce[16..]);
                IndexKey {
                    key: hchacha20(&found.key, &nonce),
                    nonce: tail,
                }
            }),
        }
    }
}

fn order<const N: usize>(picks: &[u8], operations: [u8; N]) -> [u8; N] {
    let mut out = [0; N];
    for (&pick, operation) in picks.iter().zip(operations) {
        out[pick as usize] = operation;
    }
    out
}

// Supports one ordinary PE32 image. Rejects unfamiliar layouts without attempting
// to transform them or searching for images nested in a launcher.
fn ordinary_image(bytes: &[u8]) -> bool {
    use pelite::pe32::{Pe, PeFile};
    let Ok(pe) = PeFile::from_bytes(bytes) else {
        return false;
    };
    let sections = pe.section_headers();
    (1..=12).contains(&sections.iter().count())
        && sections.iter().all(|s| {
            matches!(
                s.name(),
                Ok(".text"
                    | ".rdata"
                    | ".data"
                    | ".rsrc"
                    | ".reloc"
                    | ".adata"
                    | ".pdata"
                    | ".tls")
            )
        })
}

fn read_u64(mut file: impl Read) -> Option<u64> {
    let mut b = [0; 8];
    file.read_exact(&mut b).ok()?;
    Some(u64::from_le_bytes(b))
}

// Reads just the XP3 directory and the Hx index it points at, with bounded inflation.
fn index(mut file: impl Read + Seek) -> Option<Index> {
    let mut signature = [0; 11];
    file.read_exact(&mut signature).ok()?;
    if &signature != b"XP3\r\n \n\x1a\x8bg\x01" {
        return None;
    }
    let mut at = read_u64(&mut file)?;
    if at == 0x17 {
        file.seek(SeekFrom::Start(0x20)).ok()?;
        at = read_u64(&mut file)?;
    }
    file.seek(SeekFrom::Start(at)).ok()?;
    let mut flag = [0];
    file.read_exact(&mut flag).ok()?;
    let size = read_u64(&mut file)?;
    if size > LIMIT {
        return None;
    }
    let mut directory = vec![];
    match flag[0] {
        0 => {
            file.by_ref().take(size).read_to_end(&mut directory).ok()?;
            if directory.len() as u64 != size {
                return None;
            }
        }
        1 => {
            let expected = read_u64(&mut file)?;
            if expected > LIMIT {
                return None;
            }
            ZlibDecoder::new(file.by_ref().take(size))
                .take(expected + 1)
                .read_to_end(&mut directory)
                .ok()?;
            if directory.len() as u64 != expected {
                return None;
            }
        }
        _ => return None,
    }
    let mut remaining = directory.as_slice();
    while remaining.len() >= 12 {
        let tag = &remaining[..4];
        let length = usize::try_from(read_u64(&remaining[4..])?).ok()?;
        let (body, rest) = remaining[12..].split_at_checked(length)?;
        remaining = rest;
        if tag != b"Hxv4" {
            continue;
        }
        let offset = read_u64(body)?;
        let count = u32::from_le_bytes(body.get(8..12)?.try_into().ok()?) as u64;
        let flags = u16::from_le_bytes(body.get(12..14)?.try_into().ok()?);
        if count == 0 || count > LIMIT {
            return None;
        }
        file.seek(SeekFrom::Start(offset)).ok()?;
        let mut blob = vec![];
        file.take(count).read_to_end(&mut blob).ok()?;
        return (blob.len() as u64 == count).then_some(Index { flags, blob });
    }
    None
}

fn archive_index(path: &Path) -> Option<Index> {
    index(File::open(path).ok()?)
}

fn recover(root: &Path, exe: &str, primary: &Index) -> Result<Keys, String> {
    if exe.contains(['/', '\\', ':']) || !exe.to_ascii_lowercase().ends_with(".exe") {
        return Err(format!("{exe:?} is not an executable's name"));
    }
    let mut image = vec![];
    File::open(root.join(exe))
        .and_then(|file| file.take(LIMIT + 1).read_to_end(&mut image))
        .map_err(|e| format!("{exe}: {e}"))?;
    if image.len() as u64 > LIMIT || !ordinary_image(&image) {
        return Err(format!("{exe} is not an executable this reads"));
    }
    let analysis = recovery::analyze(&image)?;
    let others = std::fs::read_dir(root)
        .into_iter()
        .flatten()
        .flatten()
        .map(|entry| entry.path())
        .filter(|path| {
            path.extension()
                .is_some_and(|e| e.eq_ignore_ascii_case("xp3"))
        })
        .filter_map(|path| archive_index(&path));
    recovery::recover(&analysis, primary, others).map(|found| Keys::new(&found))
}

/// Fills `keys` for the game whose startup archive is `archive`, in `root`. 1: done; 0: the
/// archive isn't Hx; -1: it is, but the executable doesn't open it (`error` says why).
///
/// # Safety
/// The strings are NUL-terminated, `keys` is valid for writes and `error` for `capacity` bytes.
#[no_mangle]
unsafe extern "C" fn shiori_hx_game_keys(
    root: *const c_char,
    archive: *const c_char,
    exe: *const c_char,
    keys: *mut Keys,
    error: *mut c_char,
    capacity: usize,
) -> i32 {
    let found = std::panic::catch_unwind(|| {
        let text = |s| CStr::from_ptr(s).to_str().map_err(|e| e.to_string());
        let root = Path::new(text(root)?);
        match archive_index(&root.join(text(archive)?)) {
            Some(primary) => recover(root, text(exe)?, &primary).map(Some),
            None => Ok(None),
        }
    });
    let message = match found {
        Ok(Ok(Some(found))) => {
            keys.write(found);
            return 1;
        }
        Ok(Ok(None)) => return 0,
        Ok(Err(message)) => message,
        Err(_) => "the executable couldn't be read".to_string(),
    };
    if capacity > 0 {
        let count = message.len().min(capacity - 1);
        error.copy_from_nonoverlapping(message.as_ptr().cast(), count);
        error.add(count).write(0);
    }
    -1
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;

    #[test]
    fn only_executables_beside_the_archives() {
        let primary = Index {
            flags: 0,
            blob: vec![],
        };
        for name in ["../game.exe", "/file.exe", "a\\file.exe", "file.dll"] {
            let error = recover(Path::new("."), name, &primary).err().unwrap();
            assert!(error.contains("not an executable's name"), "{error}");
        }
        assert!(!ordinary_image(b"MZ"));
    }

    // draft-irtf-cfrg-xchacha-03, 2.2.1.
    #[test]
    fn hchacha20_vector() {
        let key: [u8; 32] = std::array::from_fn(|i| i as u8);
        let mut nonce = [0; 24];
        nonce[..16].copy_from_slice(&[
            0, 0, 0, 9, 0, 0, 0, 0x4a, 0, 0, 0, 0, 0x31, 0x41, 0x59, 0x27,
        ]);
        assert_eq!(
            hchacha20(&key, &nonce),
            [
                0x82, 0x41, 0x3b, 0x42, 0x27, 0xb2, 0x7b, 0xfe, 0xd3, 0x0e, 0x42, 0x50, 0x8a, 0x87,
                0x7d, 0x73, 0xa0, 0xf9, 0xe4, 0xd5, 0x8a, 0x74, 0xa8, 0x53, 0xc1, 0x2e, 0xc4, 0x13,
                0x26, 0xd3, 0xec, 0xdc,
            ]
        );
    }

    #[test]
    fn orders_are_inverted() {
        // Number 2 picks the first operation, 0 the second, 1 the third.
        assert_eq!(order(&[2, 0, 1], [7, 8, 9]), [8, 9, 7]);
    }

    #[test]
    fn bounded_directory() {
        let mut archive = b"XP3\r\n \n\x1a\x8bg\x01".to_vec();
        archive.extend_from_slice(&19u64.to_le_bytes());
        archive.push(0);
        archive.extend_from_slice(&26u64.to_le_bytes());
        archive.extend_from_slice(b"Hxv4");
        archive.extend_from_slice(&14u64.to_le_bytes());
        archive.extend_from_slice(&54u64.to_le_bytes());
        archive.extend_from_slice(&2u32.to_le_bytes());
        archive.extend_from_slice(&1u16.to_le_bytes());
        archive.extend_from_slice(&[42, 8]);
        let found = index(Cursor::new(&archive)).unwrap();
        assert_eq!((found.flags, found.blob), (1, vec![42, 8]));
        archive.pop();
        assert!(index(Cursor::new(&archive)).is_none());
    }

    #[test]
    fn malformed_directory() {
        let mut bytes = b"XP3\r\n \n\x1a\x8bg\x01".to_vec();
        bytes.extend_from_slice(&19u64.to_le_bytes());
        bytes.push(0);
        bytes.extend_from_slice(&u64::MAX.to_le_bytes());
        assert!(index(Cursor::new(&bytes)).is_none());
        for n in 0..bytes.len() {
            assert!(index(Cursor::new(&bytes[..n])).is_none());
        }
    }
}

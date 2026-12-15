// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
// If a copy of the MPL was not distributed with this file, You can obtain one at
// https://mozilla.org/MPL/2.0/.

// Modules prepared by Scripts/krkr2/prepare-local-hx.py from pinned MIT sources.
#[allow(dead_code)]
#[path = "../../../build/local-hx/sources/error.rs"]
mod error;
#[allow(dead_code)]
#[path = "../../../build/local-hx/sources/hxv4.rs"]
mod hxv4;
#[allow(dead_code)]
#[path = "../../../build/local-hx/sources/hxv4_native.rs"]
mod hxv4_native;
#[allow(dead_code)]
#[path = "../../../build/local-hx/sources/image.rs"]
mod image;

use flate2::read::ZlibDecoder;
use hxv4_native::Hxv4NativeFilterState;
use std::ffi::{c_char, CStr};
use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::sync::RwLock;

const LIMIT: u64 = 32 << 20;
const MAX_STREAMS: usize = 500_000;
struct Session {
    root: PathBuf,
    image: image::KrkrExeAnalysis,
    streams: Vec<Hxv4NativeFilterState>,
}
static SESSION: RwLock<Option<Session>> = RwLock::new(None);

fn leaf(name: &str, suffix: &str) -> bool {
    name.len() > suffix.len()
        && !name.contains(['/', '\\', ':'])
        && name.to_ascii_lowercase().ends_with(suffix)
}

fn handle(path: &Path) -> Option<File> {
    let file = File::open(path).ok()?;
    file.metadata().ok()?.is_file().then_some(file)
}

// Support one ordinary PE32 image. Reject unfamiliar layouts without attempting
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

// Read just the XP3 directory and the Hx descriptor, with bounded inflation.
// The existing engine callback supplies the index but not the descriptor flags.
fn index(mut file: impl Read + Seek) -> Option<(u16, Vec<u8>)> {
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
        let kind = u16::from_le_bytes(body.get(12..14)?.try_into().ok()?);
        if count == 0 || count > LIMIT {
            return None;
        }
        file.seek(SeekFrom::Start(offset)).ok()?;
        let mut bytes = vec![];
        file.take(count).read_to_end(&mut bytes).ok()?;
        return (bytes.len() as u64 == count).then_some((kind, bytes));
    }
    None
}

impl Session {
    fn new(root: &Path, name: &str) -> Option<Self> {
        if !leaf(name, ".exe") {
            return None;
        }
        let path = root.join(name);
        let mut bytes = vec![];
        handle(&path)?
            .take(LIMIT + 1)
            .read_to_end(&mut bytes)
            .ok()?;
        if bytes.len() as u64 > LIMIT || !ordinary_image(&bytes) {
            return None;
        }
        let image = image::analyze_pe_image(&path, &bytes, &bytes, 0, vec![]).ok()?;
        Some(Self {
            root: root.into(),
            image,
            streams: vec![],
        })
    }

    fn read(&self, name: &str, expected: Option<&[u8]>) -> Option<image::Hxv4ExeKeyRecovery> {
        if !leaf(name, ".xp3") {
            return None;
        }
        let (flags, blob) = index(handle(&self.root.join(name))?)?;
        if expected.is_some_and(|b| b != blob) {
            return None;
        }
        image::recover_hxv4_keys_from_analysis(&self.image, &blob, flags).ok()
    }

    fn open(&mut self, name: &str, expected: &[u8]) -> Option<Box<[Member]>> {
        let reader = self.read(name, Some(expected))?;
        if reader.index.entries.is_empty()
            || reader.index.entries.len() > MAX_STREAMS - self.streams.len()
        {
            return None;
        }
        let mut members = Vec::with_capacity(reader.index.entries.len());
        for entry in reader.index.entries {
            let mut hash = [0; 80];
            hash[..16].copy_from_slice(entry.path_hash_hex().as_bytes());
            hash[16..].copy_from_slice(entry.name_hash_hex().as_bytes());
            let slot = self.streams.len() as u64;
            self.streams.push(
                reader
                    .native_filter
                    .state_for_entry(entry.entry_key, entry.filter_flag),
            );
            members.push(Member {
                id: entry.id,
                slot,
                hash,
            });
        }
        Some(members.into_boxed_slice())
    }
}

#[repr(C)]
pub struct Member {
    id: u64,
    slot: u64,
    hash: [u8; 80],
}

// C++ provides NUL-terminated input strings and valid buffers for each call.
// Probe sessions do not mutate the playing game's state or retain any data.
#[no_mangle]
unsafe extern "C" fn local_hx_start(root: *const c_char, exe: *const c_char, probe: bool) -> bool {
    std::panic::catch_unwind(|| {
        if root.is_null() || exe.is_null() {
            return None;
        }
        let root = Path::new(CStr::from_ptr(root).to_str().ok()?);
        let session = Session::new(root, CStr::from_ptr(exe).to_str().ok()?)?;
        // Match the host's startup archive order on case-sensitive volumes.
        let primary = ["data.xp3", "Data.xp3", "DATA.XP3"]
            .into_iter()
            .find(|name| root.join(name).is_file())?;
        session.read(primary, None)?;
        if !probe {
            *SESSION.write().ok()? = Some(session);
        }
        Some(())
    })
    .ok()
    .flatten()
    .is_some()
}

#[no_mangle]
unsafe extern "C" fn local_hx_open(
    name: *const c_char,
    data: *const u8,
    size: usize,
    count: *mut usize,
) -> *mut Member {
    let result = std::panic::catch_unwind(|| {
        if name.is_null() || data.is_null() || count.is_null() || size as u64 > LIMIT {
            return None;
        }
        let file = CStr::from_ptr(name).to_str().ok()?;
        let mut session = SESSION.write().ok()?;
        session
            .as_mut()?
            .open(file, std::slice::from_raw_parts(data, size))
    });
    if let Ok(Some(members)) = result {
        *count = members.len();
        return Box::into_raw(members) as *mut Member;
    }
    std::ptr::null_mut()
}

// Only the owning C++ unique_ptr returns this exact allocation and length.
#[no_mangle]
unsafe extern "C" fn local_hx_release(members: *mut Member, count: usize) {
    drop(Box::from_raw(std::ptr::slice_from_raw_parts_mut(
        members, count,
    )));
}

#[no_mangle]
unsafe extern "C" fn local_hx_read(slot: u64, offset: u64, data: *mut u8, size: usize) {
    if data.is_null() || size == 0 || offset.checked_add(size as u64).is_none() {
        return;
    }
    if let Ok(session) = SESSION.read() {
        if let Some(stream) = session.as_ref().and_then(|s| s.streams.get(slot as usize)) {
            stream.apply(offset, std::slice::from_raw_parts_mut(data, size));
        }
    }
}

#[no_mangle]
extern "C" fn local_hx_close() {
    let mut state = SESSION.write().unwrap_or_else(|e| e.into_inner());
    *state = None;
    SESSION.clear_poison();
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;

    #[test]
    fn files_stay_at_root() {
        assert!(leaf("example.EXE", ".exe"));
        for name in [
            "../game.exe",
            "/file.exe",
            "a\\file.exe",
            "file.dll",
            ".exe",
        ] {
            assert!(!leaf(name, ".exe"));
        }
        assert!(!ordinary_image(b"MZ"));
    }

    #[test]
    fn isolated_probe() {
        let slot = std::ffi::CString::new("example.exe").unwrap();
        assert!(!unsafe { local_hx_start(std::ptr::null(), slot.as_ptr(), true) });
        assert!(SESSION.read().unwrap().is_none());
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
        assert_eq!(index(Cursor::new(&archive)), Some((1, vec![42, 8])));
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

    // Optional private test. Never add the game, extracted material or keys to Git.
    #[test]
    #[ignore]
    fn local_release() {
        let exe = PathBuf::from(std::env::var_os("KIRI_EXE").unwrap());
        let folder = exe.parent().unwrap();
        let root = std::ffi::CString::new(folder.to_str().unwrap()).unwrap();
        let name = std::ffi::CString::new(exe.file_name().unwrap().to_str().unwrap()).unwrap();
        assert!(unsafe { local_hx_start(root.as_ptr(), name.as_ptr(), true) });
        assert!(SESSION.read().unwrap().is_none());
        let mut session =
            Session::new(folder, name.to_str().unwrap()).expect("unsupported executable");
        let mut unknown_layout = std::fs::read(&exe).unwrap();
        let pe = pelite::pe32::PeFile::from_bytes(&unknown_layout).unwrap();
        let section = pelite::pe32::Pe::section_headers(pe).iter().next().unwrap();
        let pos = section.Name.as_ptr() as usize - unknown_layout.as_ptr() as usize;
        unknown_layout[pos..pos + 8].copy_from_slice(b".unknown");
        assert!(!ordinary_image(&unknown_layout));
        let mut count = 0;
        for file in std::fs::read_dir(folder).unwrap().flatten() {
            let name = file.file_name().to_str().unwrap().to_owned();
            if !leaf(&name, ".xp3") {
                continue;
            }
            let (_, mut blob) = index(handle(&file.path()).unwrap()).expect("missing index");
            let members = session.open(&name, &blob).expect("unsupported archive");
            assert!(!members.is_empty());
            blob[0] ^= 1;
            assert!(session.open(&name, &blob).is_none());
            count += 1;
        }
        assert!(count > 0);
        println!(
            "Checked {count} archives and {} streams",
            session.streams.len()
        );
    }
}

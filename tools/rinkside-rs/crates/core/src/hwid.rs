//! The machine's hardware ID, for admins' hardware bans (the match server's `Moderation`).
//!
//! Sent as `X-RinkSide-Hwid: v1;tpm=<hash>;smb=<hash>;dsk=<hash>;mac=<hash>` with the sign-in and
//! game-ticket requests only (`wants_hwid`), never to any other host. Each part is read from the
//! hardware or the firmware, not from the registry (which any user can edit):
//!
//! - `tpm`: the TPM's endorsement key, burned into the chip: its RSA modulus or ECC point, from the
//!   Platform Crypto Provider (`PCP_EKPUB`), else a raw `TPM2_ReadPublic` of the persistent EK
//!   handle through TBS. Both give the same bytes, so the hash does not depend on the path.
//! - `smb`: the SMBIOS table straight from the firmware (`GetSystemFirmwareTable('RSMB')`): the
//!   system UUID and the system and baseboard serials, OEM placeholders dropped.
//! - `dsk`: the boot disk's model and serial from the storage driver
//!   (`IOCTL_STORAGE_QUERY_PROPERTY`), made the same however the driver encodes it.
//! - `mac`: the burned-in address of the lowest physical network adapter (`PermanentPhysicalAddress`
//!   from NDIS: the registry `NetworkAddress` override changes the current address, not this one).
//!
//! A part is `SHA-256("rinkside-hwid-v1" 0 kind 0 canonical-bytes)` cut to 128 bits: the raw
//! serials never leave the machine. A part a machine lacks is left out. The server matches by
//! weight (tpm 3, smb 2, dsk 2, mac 1; one machine at 3), so faking one part is not enough.
//! Failure modes this guards against are listed in documentation/online/moderation.md.

use sha2::{Digest, Sha256};
use std::sync::OnceLock;

/// The request header.
pub const HEADER: &str = "X-RinkSide-Hwid";

/// Whether a request to the match server carries the hardware ID: sign-ins and game tickets.
pub fn wants_hwid(path: &str) -> bool {
    matches!(
        path.split('?').next().unwrap_or(""),
        "/api/register" | "/api/login" | "/api/discord/poll" | "/api/auth/main" | "/api/game-ticket"
    )
}

/// The parts found, (kind, hash), in header order. Read once per process (the TPM can take a
/// moment); empty off Windows and Linux or when nothing could be read.
pub fn parts() -> &'static [(&'static str, String)] {
    static PARTS: OnceLock<Vec<(&'static str, String)>> = OnceLock::new();
    PARTS.get_or_init(|| {
        let raw = sys::read();
        let mut out = Vec::new();
        for (kind, bytes) in [("tpm", raw.tpm), ("smb", raw.smb), ("dsk", raw.dsk), ("mac", raw.mac)] {
            if let Some(bytes) = bytes {
                out.push((kind, part_hash(kind, &bytes)));
            }
        }
        out
    })
}

/// The header value, or "" when no part could be read (the header is then not sent).
pub fn header_value() -> &'static str {
    static VALUE: OnceLock<String> = OnceLock::new();
    VALUE.get_or_init(|| {
        let parts = parts();
        if parts.is_empty() {
            return String::new();
        }
        let mut v = String::from("v1");
        for (kind, hash) in parts {
            v.push(';');
            v.push_str(kind);
            v.push('=');
            v.push_str(hash);
        }
        v
    })
}

/// One part's hash: domain-separated SHA-256, first 128 bits as lower-case hex.
pub fn part_hash(kind: &str, canonical: &[u8]) -> String {
    let mut h = Sha256::new();
    h.update(b"rinkside-hwid-v1\0");
    h.update(kind.as_bytes());
    h.update([0u8]);
    h.update(canonical);
    h.finalize()[..16].iter().map(|b| format!("{b:02x}")).collect()
}

/// The raw parts, before hashing (`None`: not found or not usable).
#[derive(Default)]
pub struct Raw {
    pub tpm: Option<Vec<u8>>,
    pub smb: Option<Vec<u8>>,
    pub dsk: Option<Vec<u8>>,
    pub mac: Option<Vec<u8>>,
}

/// Both TPM paths' hashes (Platform Crypto Provider, TBS), for the diagnostic example.
#[cfg(windows)]
pub fn tpm_paths() -> (Option<String>, Option<String>) {
    sys::tpm_paths()
}

/// Where each part came from, for the diagnostic example (`cargo run --example hwid`).
pub fn sources() -> Vec<(&'static str, &'static str)> {
    sys::sources()
}

// --- canonical forms ---------------------------------------------------------------------------

/// Serials boards and disks ship with when the maker filled in nothing: shared by many machines,
/// so they would tie strangers together. Compared upper-case with only letters and digits kept.
const PLACEHOLDERS: &[&str] = &[
    "TOBEFILLEDBYOEM", "TOBEFILLEDBYOEMTOBEFILLEDBYOEM", "DEFAULTSTRING", "SYSTEMSERIALNUMBER",
    "BASEBOARDSERIALNUMBER", "CHASSISSERIALNUMBER", "SERIALNUMBER", "NONE", "NOTSPECIFIED",
    "NOTAPPLICABLE", "NA", "OEM", "O E M", "SERIAL", "INVALID", "UNKNOWN", "EMPTY", "DEFAULT",
    "123456789", "0123456789", "1234567890", "12345678", "ABCDEFGHIJ", "XXXXXXXXXX", "FFFFFFFF",
];

/// A serial as compared: control characters and spaces dropped, upper case; `None` when it is too
/// short, all one character, or a placeholder.
pub fn clean_serial(s: &str) -> Option<String> {
    let s: String = s.chars().filter(|c| !c.is_control() && !c.is_whitespace()).collect::<String>().to_uppercase();
    let s = s.trim_matches(|c| c == '.' || c == '-' || c == '_').to_string();
    let key: String = s.chars().filter(|c| c.is_ascii_alphanumeric()).collect();
    if key.len() < 4 || key.chars().all(|c| c == key.chars().next().unwrap_or(' ')) {
        return None;
    }
    if PLACEHOLDERS.iter().any(|p| p.replace(' ', "") == key) {
        return None;
    }
    Some(s)
}

/// A disk serial made the same however the driver hands it over: some SATA drivers give it as
/// hex, some with each pair of characters swapped (ATA strings are 16-bit big-endian words). Hex
/// that decodes to printable text is decoded; then of the text and its pair-swapped form the
/// smaller is taken, so both encodings hash alike.
pub fn canonical_disk_serial(s: &str) -> Option<String> {
    let t = s.trim();
    let decoded = if t.len() >= 8 && t.len() % 2 == 0 && t.bytes().all(|b| b.is_ascii_hexdigit()) {
        let bytes: Vec<u8> = (0..t.len()).step_by(2).filter_map(|i| u8::from_str_radix(&t[i..i + 2], 16).ok()).collect();
        if bytes.iter().all(|b| b.is_ascii_graphic() || *b == b' ' || *b == 0) {
            Some(String::from_utf8_lossy(&bytes).replace('\0', ""))
        } else {
            None
        }
    } else {
        None
    };
    let raw = decoded.unwrap_or_else(|| s.trim_matches('\0').to_string());
    // Swap pairs before trimming: the padding spaces are part of the 16-bit words.
    let swapped: String = raw.as_bytes().chunks(2).flat_map(|c| c.iter().rev().copied()).map(char::from).collect();
    let a = clean_serial(&raw)?;
    match clean_serial(&swapped) {
        Some(b) if b < a => Some(b),
        _ => Some(a),
    }
}

/// An SMBIOS system UUID worth keeping: not all zeros, not all FF, not the common default.
pub fn uuid_usable(u: &[u8]) -> bool {
    const DEFAULT: [u8; 16] = [3, 0, 2, 0, 4, 0, 5, 0, 0, 6, 0, 7, 0, 8, 0, 9];
    const DEFAULT_LE: [u8; 16] = [0, 2, 0, 3, 0, 4, 0, 5, 0, 6, 0, 7, 0, 8, 0, 9];
    u.len() == 16 && !u.iter().all(|&b| b == 0) && !u.iter().all(|&b| b == 0xFF) && u != DEFAULT && u != DEFAULT_LE
}

/// A burned-in network address worth keeping: a 6-byte unicast universal address of a maker
/// other than a virtual machine's.
pub fn mac_usable(m: &[u8]) -> bool {
    const VIRTUAL_OUIS: &[[u8; 3]] = &[
        [0x00, 0x05, 0x69], [0x00, 0x0C, 0x29], [0x00, 0x1C, 0x14], [0x00, 0x50, 0x56], // VMware
        [0x08, 0x00, 0x27], [0x0A, 0x00, 0x27], // VirtualBox
        [0x00, 0x15, 0x5D], // Hyper-V
        [0x00, 0x16, 0x3E], // Xen
        [0x00, 0x1C, 0x42], // Parallels
        [0x00, 0x03, 0xFF], // Virtual PC
    ];
    m.len() == 6
        && m[0] & 0x03 == 0 // not multicast, not locally administered
        && !m.iter().all(|&b| b == 0)
        && !VIRTUAL_OUIS.iter().any(|o| m[..3] == o[..])
}

// --- SMBIOS -----------------------------------------------------------------------------------

/// The `smb` part from a raw SMBIOS table (the structures, without the RawSMBIOSData header):
/// "uuid|system serial|board serial", each usable one, or `None` when none is.
pub fn smbios_part(table: &[u8]) -> Option<Vec<u8>> {
    let mut uuid = None;
    let mut system_serial = None;
    let mut board_serial = None;
    let mut i = 0usize;
    while i + 4 <= table.len() {
        let kind = table[i];
        let len = table[i + 1] as usize;
        if len < 4 || i + len > table.len() {
            break;
        }
        let formatted = &table[i..i + len];
        // The strings follow the formatted area, each NUL-terminated, the set ended by a second NUL.
        let mut end = i + len;
        let strings_start = end;
        loop {
            if end + 1 >= table.len() {
                end = table.len();
                break;
            }
            if table[end] == 0 && table[end + 1] == 0 {
                end += 2;
                break;
            }
            end += 1;
        }
        let strings: Vec<&[u8]> = table[strings_start..end.min(table.len())].split(|&b| b == 0).filter(|s| !s.is_empty()).collect();
        let string_at = |offset: usize| -> Option<String> {
            let index = *formatted.get(offset)? as usize;
            let s = strings.get(index.checked_sub(1)?)?;
            clean_serial(&String::from_utf8_lossy(s))
        };
        match kind {
            1 => {
                system_serial = string_at(0x07);
                if len >= 0x18 && uuid_usable(&formatted[0x08..0x18]) {
                    uuid = Some(formatted[0x08..0x18].to_vec());
                }
            }
            2 => board_serial = string_at(0x07),
            127 => break, // end of table
            _ => {}
        }
        if end <= i {
            break;
        }
        i = end;
    }
    if uuid.is_none() && system_serial.is_none() && board_serial.is_none() {
        return None;
    }
    let mut out = Vec::new();
    out.extend_from_slice(&uuid.unwrap_or_default());
    out.push(b'|');
    out.extend_from_slice(system_serial.unwrap_or_default().as_bytes());
    out.push(b'|');
    out.extend_from_slice(board_serial.unwrap_or_default().as_bytes());
    Some(out)
}

// --- TPM public areas --------------------------------------------------------------------------

/// The key material of an endorsement key from a BCRYPT_RSAKEY_BLOB / BCRYPT_ECCKEY_BLOB
/// (`PCP_EKPUB`): the RSA modulus, or the ECC point X then Y.
pub fn ek_from_bcrypt_blob(b: &[u8]) -> Option<Vec<u8>> {
    let u32_at = |o: usize| b.get(o..o + 4).map(|s| u32::from_le_bytes([s[0], s[1], s[2], s[3]]) as usize);
    let magic = u32_at(0)?;
    const RSA_PUBLIC: usize = 0x3141_5352; // "RSA1"
    if magic == RSA_PUBLIC {
        let (exp, modulus) = (u32_at(8)?, u32_at(12)?);
        let start = 24 + exp;
        return b.get(start..start + modulus).filter(|m| !m.is_empty()).map(<[u8]>::to_vec);
    }
    // ECC public blobs: "ECK1" / "ECS1" families, then cbKey, then X and Y.
    let key = u32_at(4)?;
    if key == 0 || key > 132 {
        return None;
    }
    b.get(8..8 + 2 * key).map(<[u8]>::to_vec)
}

/// The key material of a TPM2B_PUBLIC (from TPM2_ReadPublic): the RSA modulus, or X then Y.
pub fn ek_from_tpm2b_public(b: &[u8]) -> Option<Vec<u8>> {
    let mut p = Reader { b, at: 0 };
    let size = p.u16()? as usize;
    let mut r = Reader { b: p.take(size)?, at: 0 };
    let kind = r.u16()?;
    r.u16()?; // nameAlg
    r.u32()?; // objectAttributes
    let policy = r.u16()? as usize;
    r.take(policy)?;
    const NULL: u16 = 0x0010;
    let symmetric = r.u16()?;
    if symmetric != NULL {
        r.u16()?;
        r.u16()?;
    }
    let scheme = r.u16()?;
    if scheme != NULL {
        r.u16()?;
    }
    match kind {
        0x0001 => {
            r.u16()?; // keyBits
            r.u32()?; // exponent
            let n = r.u16()? as usize;
            r.take(n).filter(|m| !m.is_empty()).map(<[u8]>::to_vec)
        }
        0x0023 => {
            r.u16()?; // curveID
            let kdf = r.u16()?;
            if kdf != NULL {
                r.u16()?;
            }
            let x = r.u16()? as usize;
            let mut out = r.take(x)?.to_vec();
            let y = r.u16()? as usize;
            out.extend_from_slice(r.take(y)?);
            Some(out)
        }
        _ => None,
    }
}

struct Reader<'a> {
    b: &'a [u8],
    at: usize,
}

impl<'a> Reader<'a> {
    fn take(&mut self, n: usize) -> Option<&'a [u8]> {
        let s = self.b.get(self.at..self.at.checked_add(n)?)?;
        self.at += n;
        Some(s)
    }
    fn u16(&mut self) -> Option<u16> {
        self.take(2).map(|s| u16::from_be_bytes([s[0], s[1]]))
    }
    fn u32(&mut self) -> Option<u32> {
        self.take(4).map(|s| u32::from_be_bytes([s[0], s[1], s[2], s[3]]))
    }
}

// --- the platform ------------------------------------------------------------------------------

#[cfg(windows)]
mod sys {
    use super::Raw;
    use std::sync::Mutex;
    use windows_sys::Win32::Foundation::{CloseHandle, HANDLE, INVALID_HANDLE_VALUE};
    use windows_sys::Win32::NetworkManagement::IpHelper::{FreeMibTable, GetIfTable2, MIB_IF_TABLE2};
    use windows_sys::Win32::Security::Cryptography::{
        NCryptFreeObject, NCryptGetProperty, NCryptOpenStorageProvider, MS_PLATFORM_CRYPTO_PROVIDER,
        NCRYPT_PCP_EKPUB_PROPERTY,
    };
    use windows_sys::Win32::Storage::FileSystem::{CreateFileW, FILE_SHARE_READ, FILE_SHARE_WRITE, OPEN_EXISTING};
    use windows_sys::Win32::System::Ioctl::{
        PropertyStandardQuery, StorageDeviceProperty, IOCTL_STORAGE_GET_DEVICE_NUMBER, IOCTL_STORAGE_QUERY_PROPERTY,
        STORAGE_DEVICE_DESCRIPTOR, STORAGE_DEVICE_NUMBER, STORAGE_PROPERTY_QUERY,
    };
    use windows_sys::Win32::System::IO::DeviceIoControl;
    use windows_sys::Win32::System::SystemInformation::{GetSystemFirmwareTable, GetSystemWindowsDirectoryW, RSMB};
    use windows_sys::Win32::System::TpmBaseServices::{
        Tbsi_Context_Create, Tbsip_Context_Close, Tbsip_Submit_Command, TBS_COMMAND_LOCALITY_ZERO,
        TBS_COMMAND_PRIORITY_NORMAL, TBS_CONTEXT_PARAMS, TBS_CONTEXT_PARAMS2, TBS_CONTEXT_VERSION_TWO,
    };

    static SOURCES: Mutex<Vec<(&'static str, &'static str)>> = Mutex::new(Vec::new());

    fn note(kind: &'static str, source: &'static str) {
        if let Ok(mut s) = SOURCES.lock() {
            s.push((kind, source));
        }
    }

    pub fn sources() -> Vec<(&'static str, &'static str)> {
        let _ = super::parts();
        SOURCES.lock().map(|s| s.clone()).unwrap_or_default()
    }

    /// Both TPM paths' hashes (PCP, TBS), for the diagnostic example: they must agree.
    pub fn tpm_paths() -> (Option<String>, Option<String>) {
        (tpm_pcp().map(|k| super::part_hash("tpm", &k)), tpm_tbs().map(|k| super::part_hash("tpm", &k)))
    }

    pub fn read() -> Raw {
        let tpm = tpm_pcp().map(|k| (k, "PCP_EKPUB")).or_else(|| tpm_tbs().map(|k| (k, "TPM2_ReadPublic 0x81010001")));
        note("tpm", tpm.as_ref().map_or("not found", |t| t.1));
        let smb = smbios();
        note("smb", if smb.is_some() { "GetSystemFirmwareTable RSMB" } else { "not found" });
        let dsk = disk();
        note("dsk", if dsk.is_some() { "IOCTL_STORAGE_QUERY_PROPERTY (boot disk)" } else { "not found" });
        let mac = mac();
        note("mac", if mac.is_some() { "GetIfTable2 PermanentPhysicalAddress" } else { "not found" });
        Raw { tpm: tpm.map(|t| t.0), smb, dsk, mac }
    }

    fn tpm_pcp() -> Option<Vec<u8>> {
        // SAFETY: plain NCrypt calls on buffers sized from the first call; the handle is freed.
        unsafe {
            let mut prov = 0usize;
            if NCryptOpenStorageProvider(&mut prov, MS_PLATFORM_CRYPTO_PROVIDER, 0) != 0 {
                return None;
            }
            let mut size = 0u32;
            let mut out = None;
            if NCryptGetProperty(prov, NCRYPT_PCP_EKPUB_PROPERTY, std::ptr::null_mut(), 0, &mut size, 0) == 0
                && size > 0
                && size < 4096
            {
                let mut buf = vec![0u8; size as usize];
                if NCryptGetProperty(prov, NCRYPT_PCP_EKPUB_PROPERTY, buf.as_mut_ptr(), size, &mut size, 0) == 0 {
                    buf.truncate(size as usize);
                    out = super::ek_from_bcrypt_blob(&buf);
                }
            }
            NCryptFreeObject(prov);
            out
        }
    }

    fn tpm_tbs() -> Option<Vec<u8>> {
        // TPM2_ReadPublic(0x81010001), the persistent EK handle of the TCG provisioning guidance.
        const CMD: [u8; 14] = [0x80, 0x01, 0, 0, 0, 14, 0, 0, 0x01, 0x73, 0x81, 0x01, 0x00, 0x01];
        // SAFETY: TBS context made and closed here; result buffer is bounded by its length.
        unsafe {
            let mut params: TBS_CONTEXT_PARAMS2 = std::mem::zeroed();
            params.version = TBS_CONTEXT_VERSION_TWO;
            params.Anonymous.asUINT32 = 1 << 2; // includeTpm20
            let mut ctx = std::ptr::null_mut();
            if Tbsi_Context_Create(&params as *const _ as *const TBS_CONTEXT_PARAMS, &mut ctx) != 0 {
                return None;
            }
            let mut out = vec![0u8; 4096];
            let mut len = out.len() as u32;
            let rc = Tbsip_Submit_Command(
                ctx,
                TBS_COMMAND_LOCALITY_ZERO,
                TBS_COMMAND_PRIORITY_NORMAL,
                CMD.as_ptr(),
                CMD.len() as u32,
                out.as_mut_ptr(),
                &mut len,
            );
            Tbsip_Context_Close(ctx);
            if rc != 0 || len < 10 || out[6..10] != [0, 0, 0, 0] {
                return None;
            }
            super::ek_from_tpm2b_public(&out[10..len as usize])
        }
    }

    fn smbios() -> Option<Vec<u8>> {
        // SAFETY: the size call first, then a buffer of that size.
        unsafe {
            let size = GetSystemFirmwareTable(RSMB, 0, std::ptr::null_mut(), 0);
            if size < 8 || size > 1 << 20 {
                return None;
            }
            let mut buf = vec![0u8; size as usize];
            if GetSystemFirmwareTable(RSMB, 0, buf.as_mut_ptr(), size) != size {
                return None;
            }
            // RawSMBIOSData: 4 version bytes, then the table length, then the table.
            let len = u32::from_le_bytes([buf[4], buf[5], buf[6], buf[7]]) as usize;
            super::smbios_part(&buf[8..(8 + len).min(buf.len())])
        }
    }

    fn open(path: &str) -> Option<HANDLE> {
        let wide: Vec<u16> = path.encode_utf16().chain(std::iter::once(0)).collect();
        // SAFETY: a NUL-terminated path; access 0 asks for metadata only (no admin needed).
        let h = unsafe {
            CreateFileW(
                wide.as_ptr(),
                0,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                std::ptr::null(),
                OPEN_EXISTING,
                0,
                std::ptr::null_mut(),
            )
        };
        (h != INVALID_HANDLE_VALUE && !h.is_null()).then_some(h)
    }

    fn ioctl(h: HANDLE, code: u32, input: &[u8], output: &mut [u8]) -> Option<usize> {
        let mut got = 0u32;
        // SAFETY: both buffers are valid for their lengths.
        let ok = unsafe {
            DeviceIoControl(
                h,
                code,
                input.as_ptr().cast(),
                input.len() as u32,
                output.as_mut_ptr().cast(),
                output.len() as u32,
                &mut got,
                std::ptr::null_mut(),
            )
        };
        (ok != 0).then_some(got as usize)
    }

    fn disk() -> Option<Vec<u8>> {
        let mut dir = [0u16; 260];
        // SAFETY: buffer length passed.
        let n = unsafe { GetSystemWindowsDirectoryW(dir.as_mut_ptr(), dir.len() as u32) } as usize;
        let windows = String::from_utf16_lossy(&dir[..n.min(dir.len())]);
        let letter = windows.chars().next().filter(char::is_ascii_alphabetic)?;
        let volume = open(&format!("\\\\.\\{letter}:"))?;
        let mut number = [0u8; std::mem::size_of::<STORAGE_DEVICE_NUMBER>()];
        let got = ioctl(volume, IOCTL_STORAGE_GET_DEVICE_NUMBER, &[], &mut number);
        // SAFETY: handle from open.
        unsafe { CloseHandle(volume) };
        got?; // a volume over several disks (RAID, Storage Spaces) has no one number
        let disk_number = u32::from_le_bytes([number[4], number[5], number[6], number[7]]);
        let disk = open(&format!("\\\\.\\PhysicalDrive{disk_number}"))?;
        // SAFETY: a zeroed query of the standard device property.
        let mut query: STORAGE_PROPERTY_QUERY = unsafe { std::mem::zeroed() };
        query.PropertyId = StorageDeviceProperty;
        query.QueryType = PropertyStandardQuery;
        // SAFETY: viewing the plain-data query as bytes for the call.
        let q = unsafe {
            std::slice::from_raw_parts(&query as *const _ as *const u8, std::mem::size_of::<STORAGE_PROPERTY_QUERY>())
        };
        let mut out = vec![0u8; 4096];
        let got = ioctl(disk, IOCTL_STORAGE_QUERY_PROPERTY, q, &mut out);
        // SAFETY: handle from open.
        unsafe { CloseHandle(disk) };
        let got = got?;
        if got < std::mem::size_of::<STORAGE_DEVICE_DESCRIPTOR>() {
            return None;
        }
        out.truncate(got);
        let field = |at: usize| -> Option<String> {
            let offset = u32::from_le_bytes(out.get(at..at + 4)?.try_into().ok()?) as usize;
            if offset == 0 || offset >= out.len() {
                return None;
            }
            let s = &out[offset..];
            let end = s.iter().position(|&b| b == 0).unwrap_or(s.len());
            Some(String::from_utf8_lossy(&s[..end]).into_owned())
        };
        // STORAGE_DEVICE_DESCRIPTOR: ProductIdOffset at 16, SerialNumberOffset at 24.
        let serial = super::canonical_disk_serial(&field(24)?)?;
        let model = field(16).map(|m| m.trim().to_uppercase()).unwrap_or_default();
        Some(format!("{model}|{serial}").into_bytes())
    }

    fn mac() -> Option<Vec<u8>> {
        // SAFETY: the table is read within its NumEntries and freed with FreeMibTable.
        unsafe {
            let mut table: *mut MIB_IF_TABLE2 = std::ptr::null_mut();
            if GetIfTable2(&mut table) != 0 || table.is_null() {
                return None;
            }
            let count = (*table).NumEntries as usize;
            let rows = std::slice::from_raw_parts((*table).Table.as_ptr(), count);
            let mut best: Option<Vec<u8>> = None;
            for row in rows {
                let flags = row.InterfaceAndOperStatusFlags._bitfield;
                let hardware = flags & 1 != 0;
                let filter = flags & 2 != 0;
                // Ethernet (6) or Wi-Fi (71), on real hardware, not an NDIS filter's copy.
                if !hardware || filter || !(row.Type == 6 || row.Type == 71) || row.PhysicalAddressLength != 6 {
                    continue;
                }
                let m = row.PermanentPhysicalAddress[..6].to_vec();
                if super::mac_usable(&m) && best.as_ref().is_none_or(|b| m < *b) {
                    best = Some(m);
                }
            }
            FreeMibTable(table.cast());
            best
        }
    }
}

#[cfg(target_os = "linux")]
mod sys {
    //! Linux: what sysfs shows an ordinary user. No TPM (its EK needs tpm2-tools and rights).
    use super::Raw;
    use std::fs;

    pub fn sources() -> Vec<(&'static str, &'static str)> {
        vec![("tpm", "not read on Linux"), ("smb", "/sys/class/dmi/id"), ("dsk", "/sys/block/*/device"), ("mac", "/sys/class/net")]
    }

    pub fn read() -> Raw {
        Raw { tpm: None, smb: smbios(), dsk: disk(), mac: mac() }
    }

    fn read_trim(path: &str) -> Option<String> {
        fs::read_to_string(path).ok().map(|s| s.trim().to_string()).filter(|s| !s.is_empty())
    }

    fn smbios() -> Option<Vec<u8>> {
        // product_uuid and the serials are root-only on most systems; the DMI table too.
        let uuid = read_trim("/sys/class/dmi/id/product_uuid").and_then(|u| {
            let hex: String = u.chars().filter(char::is_ascii_hexdigit).collect();
            (hex.len() == 32).then(|| (0..32).step_by(2).filter_map(|i| u8::from_str_radix(&hex[i..i + 2], 16).ok()).collect::<Vec<u8>>())
        }).filter(|u| super::uuid_usable(u));
        let system = read_trim("/sys/class/dmi/id/product_serial").and_then(|s| super::clean_serial(&s));
        let board = read_trim("/sys/class/dmi/id/board_serial").and_then(|s| super::clean_serial(&s));
        if uuid.is_none() && system.is_none() && board.is_none() {
            return None;
        }
        let mut out = uuid.unwrap_or_default();
        out.push(b'|');
        out.extend_from_slice(system.unwrap_or_default().as_bytes());
        out.push(b'|');
        out.extend_from_slice(board.unwrap_or_default().as_bytes());
        Some(out)
    }

    fn disk() -> Option<Vec<u8>> {
        // The disk holding /: its sysfs block device's serial (NVMe and SCSI expose one).
        let mut names: Vec<String> = fs::read_dir("/sys/block").ok()?.flatten()
            .map(|e| e.file_name().to_string_lossy().into_owned())
            .filter(|n| n.starts_with("nvme") || n.starts_with("sd") || n.starts_with("vd"))
            .collect();
        names.sort();
        for name in names {
            let serial = read_trim(&format!("/sys/block/{name}/device/serial"))
                .or_else(|| read_trim(&format!("/sys/block/{name}/device/wwid")));
            if let Some(serial) = serial.and_then(|s| super::canonical_disk_serial(&s)) {
                let model = read_trim(&format!("/sys/block/{name}/device/model")).unwrap_or_default().to_uppercase();
                return Some(format!("{model}|{serial}").into_bytes());
            }
        }
        None
    }

    fn mac() -> Option<Vec<u8>> {
        let mut best: Option<Vec<u8>> = None;
        for e in fs::read_dir("/sys/class/net").ok()?.flatten() {
            let path = e.path();
            // A real device (has a device link) with a burned-in address (addr_assign_type 0).
            if !path.join("device").exists() || read_trim(&format!("{}/addr_assign_type", path.display())).as_deref() != Some("0") {
                continue;
            }
            let Some(text) = read_trim(&format!("{}/address", path.display())) else { continue };
            let m: Vec<u8> = text.split(':').filter_map(|p| u8::from_str_radix(p, 16).ok()).collect();
            if super::mac_usable(&m) && best.as_ref().is_none_or(|b| m < *b) {
                best = Some(m);
            }
        }
        best
    }
}

#[cfg(not(any(windows, target_os = "linux")))]
mod sys {
    use super::Raw;
    pub fn read() -> Raw {
        Raw::default()
    }
    pub fn sources() -> Vec<(&'static str, &'static str)> {
        Vec::new()
    }
}

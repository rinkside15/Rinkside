//! The Fire frame header in front of every Blaze 3 packet (BlazeSDK `FireFrame`):
//!
//! ```text
//! 0  size (u16 BE, low 16 bits of the payload length)
//! 2  component (u16 BE)        4  command (u16 BE)        6  error code (u16 BE, top half of the 32-bit code)
//! 8  msg type << 4 | user index
//! 9  options << 4 | msg num bits 16..20     10  msg num bits 0..16 (BE)
//! 12 [JUMBO_FRAME] size bits 16..32 (u16 BE)
//!    [HAS_CONTEXT] context bits 0..32 (BE), then [JUMBO_CONTEXT] context bits 32..64 (BE)
//! ```
//!
//! BlazeSDK allocates whatever size a header claims (up to 4 GiB with JUMBO_FRAME) before reading
//! it; here a frame over `max_payload` is refused from the header alone.

use std::fmt;
use std::io::{self, Read};

pub const MIN_HEADER: usize = 12;
pub const MAX_HEADER: usize = 22;

pub const OPT_JUMBO_FRAME: u8 = 0x1;
pub const OPT_HAS_CONTEXT: u8 = 0x2;
pub const OPT_IMMEDIATE: u8 = 0x4;
pub const OPT_JUMBO_CONTEXT: u8 = 0x8;

pub const MSG_MESSAGE: u8 = 0;
pub const MSG_REPLY: u8 = 1;
pub const MSG_NOTIFICATION: u8 = 2;
pub const MSG_ERROR_REPLY: u8 = 3;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Header {
    pub component: u16,
    pub command: u16,
    pub error_code: u16,
    /// 4 bits: `MSG_*`.
    pub msg_type: u8,
    /// 4 bits.
    pub user_index: u8,
    /// 4 bits: `OPT_*`.
    pub options: u8,
    /// 20 bits.
    pub msg_num: u32,
    pub context: u64,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum FrameError {
    TooLarge { len: u64, max: usize },
}

impl fmt::Display for FrameError {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        write!(f, "{self:?}")
    }
}

impl std::error::Error for FrameError {}

impl Header {
    /// Header length the first 12 bytes call for.
    pub fn len_from(first: &[u8]) -> usize {
        let options = first[9] >> 4;
        let mut n = MIN_HEADER;
        if options & OPT_JUMBO_FRAME != 0 {
            n += 2;
        }
        if options & OPT_HAS_CONTEXT != 0 {
            n += if options & OPT_JUMBO_CONTEXT != 0 { 8 } else { 4 };
        }
        n
    }

    /// Parses a header at the start of `buf`: `Ok(None)` until the whole header is there, then
    /// the header, its length and the payload length (refused above `max_payload`).
    pub fn parse(buf: &[u8], max_payload: usize) -> Result<Option<(Header, usize, usize)>, FrameError> {
        if buf.len() < MIN_HEADER {
            return Ok(None);
        }
        let hlen = Header::len_from(buf);
        if buf.len() < hlen {
            return Ok(None);
        }
        let be16 = |i: usize| u16::from_be_bytes([buf[i], buf[i + 1]]);
        let be32 = |i: usize| u32::from_be_bytes([buf[i], buf[i + 1], buf[i + 2], buf[i + 3]]);
        let options = buf[9] >> 4;
        let mut size = be16(0) as u64;
        let mut pos = MIN_HEADER;
        if options & OPT_JUMBO_FRAME != 0 {
            size |= (be16(12) as u64) << 16;
            pos += 2;
        }
        let mut context = 0;
        if options & OPT_HAS_CONTEXT != 0 {
            context = be32(pos) as u64;
            if options & OPT_JUMBO_CONTEXT != 0 {
                context |= (be32(pos + 4) as u64) << 32;
            }
        }
        if size > max_payload as u64 {
            return Err(FrameError::TooLarge { len: size, max: max_payload });
        }
        let h = Header {
            component: be16(2),
            command: be16(4),
            error_code: be16(6),
            msg_type: buf[8] >> 4,
            user_index: buf[8] & 0xF,
            options,
            msg_num: ((buf[9] & 0xF) as u32) << 16 | be16(10) as u32,
            context,
        };
        Ok(Some((h, hlen, size as usize)))
    }

    /// Appends header + payload. JUMBO_FRAME is set for payloads over 64 KiB (and kept if set).
    pub fn write(&self, payload: &[u8], out: &mut Vec<u8>) {
        let size = payload.len() as u32;
        let mut options = self.options & 0xF;
        if size > 0xFFFF {
            options |= OPT_JUMBO_FRAME;
        }
        out.extend_from_slice(&(size as u16).to_be_bytes());
        out.extend_from_slice(&self.component.to_be_bytes());
        out.extend_from_slice(&self.command.to_be_bytes());
        out.extend_from_slice(&self.error_code.to_be_bytes());
        out.push((self.msg_type << 4) | (self.user_index & 0xF));
        out.push((options << 4) | ((self.msg_num >> 16) & 0xF) as u8);
        out.extend_from_slice(&(self.msg_num as u16).to_be_bytes());
        if options & OPT_JUMBO_FRAME != 0 {
            out.extend_from_slice(&((size >> 16) as u16).to_be_bytes());
        }
        if options & OPT_HAS_CONTEXT != 0 {
            out.extend_from_slice(&(self.context as u32).to_be_bytes());
            if options & OPT_JUMBO_CONTEXT != 0 {
                out.extend_from_slice(&((self.context >> 32) as u32).to_be_bytes());
            }
        }
        out.extend_from_slice(payload);
    }

    /// The reply header BlazeSDK makes from a request: same fields and options, REPLY, or
    /// ERROR_REPLY with the top half of a 32-bit error code.
    pub fn reply(&self, error: u32) -> Header {
        Header {
            msg_type: if error == 0 { MSG_REPLY } else { MSG_ERROR_REPLY },
            error_code: (error >> 16) as u16,
            ..*self
        }
    }
}

/// Reads one frame from a blocking stream.
pub fn read_frame(r: &mut impl Read, max_payload: usize) -> io::Result<(Header, Vec<u8>)> {
    let mut head = [0u8; MAX_HEADER];
    r.read_exact(&mut head[..MIN_HEADER])?;
    let hlen = Header::len_from(&head);
    r.read_exact(&mut head[MIN_HEADER..hlen])?;
    let (h, _, len) = Header::parse(&head[..hlen], max_payload)
        .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?
        .expect("whole header read");
    let mut payload = vec![0; len];
    r.read_exact(&mut payload)?;
    Ok((h, payload))
}

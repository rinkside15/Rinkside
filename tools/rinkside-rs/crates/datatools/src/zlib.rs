//! Compression that matches CPython's byte for byte. CPython links stock zlib (1.3.1 in
//! 3.12), so compression calls stock zlib through libz-sys directly: zlib-rs and miniz
//! produce valid but different streams, and going through flate2 would let another
//! workspace crate's flate2 features pick the backend.
use std::io::Read;

/// `zlib.compress(data, level, wbits)`: wbits 31 is gzip (mtime 0, the zlib build's OS
/// byte), what `gzip.compress(data, level, mtime=0)` returns.
pub fn compress(data: &[u8], level: i32, wbits: i32) -> Vec<u8> {
    use libz_sys::*;
    use std::ffi::c_void;
    extern "C" {
        fn calloc(n: usize, size: usize) -> *mut c_void;
        fn free(p: *mut c_void);
    }
    // libz-sys types zalloc/zfree as non-null fn pointers, so give zlib its default
    // allocator explicitly instead of Z_NULL.
    extern "C" fn za(_: voidpf, items: uInt, size: uInt) -> voidpf {
        unsafe { calloc(items as usize, size as usize) }
    }
    extern "C" fn zf(_: voidpf, p: voidpf) {
        unsafe { free(p) }
    }
    unsafe {
        let mut m = std::mem::MaybeUninit::<z_stream>::zeroed();
        std::ptr::addr_of_mut!((*m.as_mut_ptr()).zalloc).write(za);
        std::ptr::addr_of_mut!((*m.as_mut_ptr()).zfree).write(zf);
        let mut s = m.assume_init();
        let rc = deflateInit2_(&mut s, level, Z_DEFLATED, wbits, 8, Z_DEFAULT_STRATEGY,
                               zlibVersion(), std::mem::size_of::<z_stream>() as i32);
        assert_eq!(rc, Z_OK, "deflateInit2");
        let mut out = vec![0u8; deflateBound(&mut s, data.len() as uLong) as usize + 64];
        s.next_in = data.as_ptr() as *mut _;
        s.avail_in = data.len() as uInt;
        s.next_out = out.as_mut_ptr();
        s.avail_out = out.len() as uInt;
        let rc = deflate(&mut s, Z_FINISH);
        assert_eq!(rc, Z_STREAM_END, "deflate");
        out.truncate(s.total_out as usize);
        deflateEnd(&mut s);
        out
    }
}

pub fn gzip(data: &[u8], level: i32) -> Vec<u8> {
    compress(data, level, 31)
}

/// `gzip.decompress`.
pub fn gunzip(data: &[u8]) -> std::io::Result<Vec<u8>> {
    let mut out = Vec::new();
    flate2::read::MultiGzDecoder::new(data).read_to_end(&mut out)?;
    Ok(out)
}

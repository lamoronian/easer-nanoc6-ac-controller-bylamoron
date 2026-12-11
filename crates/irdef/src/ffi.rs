//! Safe wrapper over the C API in core/include/irdef/irdef_c.h. All `unsafe` in the crate lives here.
//!
//! Errors are the C API's `"<code>: <message>"` strings. The C API keeps process-wide state for library
//! protocols, so a `Model` is neither `Send` nor `Sync` (raw pointer) and the tool uses it from one thread.
use std::ffi::{c_char, c_int, CString};

#[repr(C)]
struct RawModel {
    _private: [u8; 0],
}

extern "C" {
    fn irdef_load(model_json: *const c_char, err: *mut c_char, errcap: usize) -> *mut RawModel;
    fn irdef_free(model: *mut RawModel);
    fn irdef_encode_state(
        model: *const RawModel,
        state_json: *const c_char,
        frames_hex: *mut c_char,
        cap: usize,
        err: *mut c_char,
        errcap: usize,
    ) -> c_int;
    fn irdef_encode_command(
        model: *const RawModel,
        name: *const c_char,
        frames_hex: *mut c_char,
        cap: usize,
        err: *mut c_char,
        errcap: usize,
    ) -> c_int;
    fn irdef_decode_frames(
        model: *const RawModel,
        frames_hex: *const c_char,
        result_json: *mut c_char,
        cap: usize,
        err: *mut c_char,
        errcap: usize,
    ) -> c_int;
    fn irdef_decode_wave(
        model: *const RawModel,
        us: *const u32,
        n: usize,
        frames_hex: *mut c_char,
        cap: usize,
        err: *mut c_char,
        errcap: usize,
    ) -> c_int;
    fn irdef_encode_wave(
        model: *const RawModel,
        frames_hex: *const c_char,
        us: *mut u32,
        cap: usize,
        n: *mut usize,
        err: *mut c_char,
        errcap: usize,
    ) -> c_int;
    fn irdef_apply_change(
        model: *const RawModel,
        prev_json: *const c_char,
        change_json: *const c_char,
        state_json: *mut c_char,
        cap: usize,
        err: *mut c_char,
        errcap: usize,
    ) -> c_int;
}

const ERR_CAP: usize = 512;
const START_CAP: usize = 1024;
const MAX_CAP: usize = 1 << 26;

pub type Result<T> = std::result::Result<T, String>;

fn cstr(s: &str) -> Result<CString> {
    CString::new(s).map_err(|_| "bad_input: text contains a NUL character".to_string())
}

fn buf_text(buf: &[u8]) -> String {
    let end = buf.iter().position(|&b| b == 0).unwrap_or(buf.len());
    String::from_utf8_lossy(&buf[..end]).into_owned()
}

fn is_buffer_error(e: &str) -> bool {
    e.starts_with("buffer:")
}

/// Runs `call(out, cap, err, errcap)` with a growing output buffer until it no longer reports `buffer`.
fn text_call(mut call: impl FnMut(*mut c_char, usize, *mut c_char, usize) -> c_int) -> Result<String> {
    let mut cap = START_CAP;
    loop {
        let mut out = vec![0u8; cap];
        let mut err = vec![0u8; ERR_CAP];
        let rc = call(out.as_mut_ptr().cast(), cap, err.as_mut_ptr().cast(), ERR_CAP);
        if rc == 0 {
            return Ok(buf_text(&out));
        }
        let e = buf_text(&err);
        if is_buffer_error(&e) && cap < MAX_CAP {
            cap *= 4;
            continue;
        }
        return Err(e);
    }
}

pub struct Model {
    ptr: *mut RawModel,
}

impl Model {
    /// Parses and validates a model definition (JSON).
    pub fn load(model_json: &str) -> Result<Model> {
        let json = cstr(model_json)?;
        let mut err = vec![0u8; ERR_CAP];
        // SAFETY: `json` is NUL-terminated and `err` has ERR_CAP writable bytes.
        let ptr = unsafe { irdef_load(json.as_ptr(), err.as_mut_ptr().cast(), ERR_CAP) };
        if ptr.is_null() {
            let e = buf_text(&err);
            return Err(if e.is_empty() { "internal: irdef_load failed".to_string() } else { e });
        }
        Ok(Model { ptr })
    }

    pub fn encode_state(&self, state_json: &str) -> Result<String> {
        let s = cstr(state_json)?;
        // SAFETY: self.ptr is a live model; all pointers are valid for the sizes passed.
        text_call(|out, cap, err, errcap| unsafe { irdef_encode_state(self.ptr, s.as_ptr(), out, cap, err, errcap) })
    }

    pub fn encode_command(&self, name: &str) -> Result<String> {
        let s = cstr(name)?;
        // SAFETY: as in `encode_state`.
        text_call(|out, cap, err, errcap| unsafe { irdef_encode_command(self.ptr, s.as_ptr(), out, cap, err, errcap) })
    }

    /// Returns the state JSON, or `{"command":"<name>"}` for a command.
    pub fn decode_frames(&self, frames_hex: &str) -> Result<String> {
        let s = cstr(frames_hex)?;
        // SAFETY: as in `encode_state`.
        text_call(|out, cap, err, errcap| unsafe { irdef_decode_frames(self.ptr, s.as_ptr(), out, cap, err, errcap) })
    }

    /// `us` starts with a mark. Returns the frames as upper-case hex separated by ';'.
    pub fn decode_wave(&self, us: &[u32]) -> Result<String> {
        // SAFETY: `us` is valid for `us.len()` reads; other pointers as in `encode_state`.
        text_call(|out, cap, err, errcap| unsafe {
            irdef_decode_wave(self.ptr, us.as_ptr(), us.len(), out, cap, err, errcap)
        })
    }

    pub fn encode_wave(&self, frames_hex: &str) -> Result<Vec<u32>> {
        let s = cstr(frames_hex)?;
        let mut cap = START_CAP;
        loop {
            let mut us = vec![0u32; cap];
            let mut err = vec![0u8; ERR_CAP];
            let mut n: usize = 0;
            // SAFETY: `us` has `cap` writable elements, `n` and `err` are valid for writes.
            let rc = unsafe {
                irdef_encode_wave(self.ptr, s.as_ptr(), us.as_mut_ptr(), cap, &mut n, err.as_mut_ptr().cast(), ERR_CAP)
            };
            if rc == 0 {
                us.truncate(n);
                return Ok(us);
            }
            let e = buf_text(&err);
            if is_buffer_error(&e) && cap < MAX_CAP {
                // On a buffer error `n` is the count needed.
                cap = n.max(cap * 2);
                continue;
            }
            return Err(e);
        }
    }

    /// The state after `change` (JSON objects of field values), with the definition's rules applied. Neither the app
    /// nor the check tool uses it at present.
    pub fn apply_change(&self, prev_json: &str, change_json: &str) -> Result<String> {
        let p = cstr(prev_json)?;
        let c = cstr(change_json)?;
        // SAFETY: as in `encode_state`.
        text_call(|out, cap, err, errcap| unsafe {
            irdef_apply_change(self.ptr, p.as_ptr(), c.as_ptr(), out, cap, err, errcap)
        })
    }
}

impl Drop for Model {
    fn drop(&mut self) {
        // SAFETY: `ptr` came from irdef_load and is freed exactly once.
        unsafe { irdef_free(self.ptr) }
    }
}

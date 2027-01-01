/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Replaces Services/RequestServer/Rust/src/lib.rs on CuBit
 * (compat/overlay/replacements.txt):
 * - take_over_transport takes CuBit's launch channel (<cubit/channels.h>
 *   cubit_channel_launcher) via libipc_rust::transport::Transport::take_launch_channel()
 *   instead of INHERITED_HANDLES=ipc:socket:<fd>.
 * - HTTP::DiskCache is enabled using CuBit's FS-036 cross-process byte-range
 *   locks and real statfs/fstatfs volume space reporting.
 */

//! The RequestServer service: the process that makes the network requests of the browser.

#[cfg(any(feature = "allocator", test))]
extern crate ladybird_allocator;

#[path = "../../../../Libraries/RustDemangle.rs"]
mod rust_demangle;

#[path = "../../../../Libraries/RustPanic.rs"]
mod rust_panic;

pub mod ipc_types;

mod aia;
mod alternative_services;
mod byte_queue;
mod certificate_exceptions;
mod client;
mod curl;
mod curl_sys;
mod debug;
mod dns;
mod network_usage;
mod openssl;
mod openssl_sys;
mod pipe;
mod request;
mod resource_substitution;
mod response_body_filter;
mod server;
mod socket;
mod stats_log;
#[cfg(target_os = "macos")]
mod system_trust_macos;
#[cfg(windows)]
mod system_trust_windows;
mod tls;

mod websocket;
mod websocket_web_request;
mod wire_log;

#[cfg(all(test, unix))]
mod tests;

mod cubit_sqlite_vfs {
    use core::ffi::{CStr, c_char, c_int, c_void};
    use std::ptr;
    use std::sync::{Mutex, Once};

    const SQLITE_OK: c_int = 0;
    const SQLITE_CANTOPEN: c_int = 14;

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct Sqlite3IoMethodsV1 {
        i_version: c_int,
        methods: [*const c_void; 12],
    }

    #[repr(C)]
    struct Sqlite3File {
        p_methods: *const Sqlite3IoMethodsV1,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct Sqlite3Vfs {
        i_version: c_int,
        sz_os_file: c_int,
        mx_pathname: c_int,
        p_next: *mut Sqlite3Vfs,
        z_name: *const c_char,
        p_app_data: *mut c_void,
        x_open: Option<
            unsafe extern "C" fn(*mut Sqlite3Vfs, *const c_char, *mut Sqlite3File, c_int, *mut c_int) -> c_int,
        >,
        x_delete: Option<unsafe extern "C" fn(*mut Sqlite3Vfs, *const c_char, c_int) -> c_int>,
        x_access: Option<unsafe extern "C" fn(*mut Sqlite3Vfs, *const c_char, c_int, *mut c_int) -> c_int>,
        x_full_pathname: Option<unsafe extern "C" fn(*mut Sqlite3Vfs, *const c_char, c_int, *mut c_char) -> c_int>,
        x_dl_open: *const c_void,
        x_dl_error: *const c_void,
        x_dl_sym: *const c_void,
        x_dl_close: *const c_void,
        x_randomness: *const c_void,
        x_sleep: *const c_void,
        x_current_time: *const c_void,
        x_get_last_error: *const c_void,
        x_current_time_int64: *const c_void,
        x_set_system_call: *const c_void,
        x_get_system_call: *const c_void,
        x_next_system_call: *const c_void,
    }

    unsafe extern "C" {
        fn sqlite3_vfs_find(z_vfs_name: *const c_char) -> *mut Sqlite3Vfs;
        fn sqlite3_vfs_register(p_vfs: *mut Sqlite3Vfs, make_default: c_int) -> c_int;
    }

    static REGISTER_ONCE: Once = Once::new();
    static IO_CACHE_LOCK: Mutex<()> = Mutex::new(());
    static mut IO_ORIG: [*const Sqlite3IoMethodsV1; 8] = [ptr::null(); 8];
    static mut IO_V1: [Sqlite3IoMethodsV1; 8] = [Sqlite3IoMethodsV1 {
        i_version: 1,
        methods: [ptr::null(); 12],
    }; 8];
    static mut CUBIT_VFS: Sqlite3Vfs = Sqlite3Vfs {
        i_version: 2,
        sz_os_file: 0,
        mx_pathname: 0,
        p_next: ptr::null_mut(),
        z_name: c"cubit-unix".as_ptr(),
        p_app_data: ptr::null_mut(),
        x_open: None,
        x_delete: None,
        x_access: None,
        x_full_pathname: None,
        x_dl_open: ptr::null(),
        x_dl_error: ptr::null(),
        x_dl_sym: ptr::null(),
        x_dl_close: ptr::null(),
        x_randomness: ptr::null(),
        x_sleep: ptr::null(),
        x_current_time: ptr::null(),
        x_get_last_error: ptr::null(),
        x_current_time_int64: ptr::null(),
        x_set_system_call: ptr::null(),
        x_get_system_call: ptr::null(),
        x_next_system_call: ptr::null(),
    };

    unsafe fn downgrade_io_methods(orig: *const Sqlite3IoMethodsV1) -> *const Sqlite3IoMethodsV1 {
        if orig.is_null() || unsafe { (*orig).i_version } <= 1 {
            return orig;
        }
        let _guard = IO_CACHE_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        for i in 0..8 {
            let slot = unsafe { IO_ORIG[i] };
            if slot == orig {
                return unsafe { &raw const IO_V1[i] };
            }
            if slot.is_null() {
                let mut copy = unsafe { *orig };
                copy.i_version = 1;
                unsafe {
                    IO_V1[i] = copy;
                    IO_ORIG[i] = orig;
                    return &raw const IO_V1[i];
                }
            }
        }
        orig
    }

    unsafe extern "C" fn cubit_open(
        p_vfs: *mut Sqlite3Vfs,
        z_name: *const c_char,
        p_file: *mut Sqlite3File,
        flags: c_int,
        p_out_flags: *mut c_int,
    ) -> c_int {
        let orig = unsafe { (*p_vfs).p_app_data.cast::<Sqlite3Vfs>() };
        let Some(open_fn) = (unsafe { (*orig).x_open }) else {
            return SQLITE_CANTOPEN;
        };
        let rc = unsafe { open_fn(orig, z_name, p_file, flags, p_out_flags) };
        if rc == SQLITE_OK && !p_file.is_null() {
            unsafe {
                (*p_file).p_methods = downgrade_io_methods((*p_file).p_methods);
            }
        }
        rc
    }

    unsafe extern "C" fn cubit_delete(p_vfs: *mut Sqlite3Vfs, z_name: *const c_char, sync_dir: c_int) -> c_int {
        let orig = unsafe { (*p_vfs).p_app_data.cast::<Sqlite3Vfs>() };
        match unsafe { (*orig).x_delete } {
            Some(delete_fn) => unsafe { delete_fn(orig, z_name, sync_dir) },
            None => SQLITE_CANTOPEN,
        }
    }

    unsafe extern "C" fn cubit_access(
        p_vfs: *mut Sqlite3Vfs,
        z_name: *const c_char,
        flags: c_int,
        p_res_out: *mut c_int,
    ) -> c_int {
        let orig = unsafe { (*p_vfs).p_app_data.cast::<Sqlite3Vfs>() };
        match unsafe { (*orig).x_access } {
            Some(access_fn) => unsafe { access_fn(orig, z_name, flags, p_res_out) },
            None => SQLITE_CANTOPEN,
        }
    }

    // CuBit has no symlinks and enforces least-privilege prefix scopes on
    // filesystem.svc; walking lstat() over parent directories outside the
    // delegated cache prefix fails with EACCES. Canonical absolute paths pass
    // straight through.
    unsafe extern "C" fn cubit_full_pathname(
        p_vfs: *mut Sqlite3Vfs,
        z_name: *const c_char,
        n_out: c_int,
        z_out: *mut c_char,
    ) -> c_int {
        if z_name.is_null() || z_out.is_null() || n_out <= 1 {
            return SQLITE_CANTOPEN;
        }
        let bytes = unsafe { CStr::from_ptr(z_name) }.to_bytes();
        if bytes.first() == Some(&b'/') {
            if bytes.len() + 1 > n_out as usize {
                return SQLITE_CANTOPEN;
            }
            unsafe {
                ptr::copy_nonoverlapping(bytes.as_ptr().cast::<c_char>(), z_out, bytes.len());
                *z_out.add(bytes.len()) = 0;
            }
            return SQLITE_OK;
        }
        let orig = unsafe { (*p_vfs).p_app_data.cast::<Sqlite3Vfs>() };
        match unsafe { (*orig).x_full_pathname } {
            Some(full_fn) => unsafe { full_fn(orig, z_name, n_out, z_out) },
            None => SQLITE_CANTOPEN,
        }
    }

    pub fn register() {
        REGISTER_ONCE.call_once(|| unsafe {
            let orig = sqlite3_vfs_find(ptr::null());
            if orig.is_null() {
                return;
            }
            let mut vfs = *orig;
            vfs.i_version = vfs.i_version.min(2);
            vfs.p_next = ptr::null_mut();
            vfs.z_name = c"cubit-unix".as_ptr();
            vfs.p_app_data = orig.cast::<c_void>();
            vfs.x_open = Some(cubit_open);
            vfs.x_delete = Some(cubit_delete);
            vfs.x_access = Some(cubit_access);
            vfs.x_full_pathname = Some(cubit_full_pathname);
            CUBIT_VFS = vfs;
            let _ = sqlite3_vfs_register(&raw mut CUBIT_VFS, 1);
        });
    }
}

mod entry {
    use core::ffi::c_void;
    use libhttp_rust::disk_cache::{DiskCache, Mode as DiskCacheMode};
    use libipc_rust::transport::Transport;
    use std::ffi::CString;
    use std::path::{Path, PathBuf};

    use crate::curl_sys::{CURL_GLOBAL_DEFAULT, CURLE_OK, curl_global_init};
    use crate::resource_substitution::ResourceSubstitutionMap;
    use crate::server::{self, Options};
    use crate::stats_log::{SampleAllocators, StatsLog};
    use crate::tls;

    /// Takes over this helper's CuBit launch channel (<cubit/channels.h> cubit_channel_launcher).
    fn take_over_transport(_: &str) -> Result<Transport, String> {
        Transport::take_launch_channel().map_err(|error| format!("could not take CuBit launch channel: {error}"))
    }

    /// Bytes that one side of the C++ boundary lends to the other for the duration of a call.
    #[repr(C)]
    pub struct FfiBytes {
        data: *const u8,
        length: usize,
    }

    impl FfiBytes {
        fn lend(bytes: &[u8]) -> Self {
            Self {
                data: bytes.as_ptr(),
                length: bytes.len(),
            }
        }

        /// # Safety
        /// The bytes must be readable, or the length zero.
        unsafe fn as_slice(&self) -> &[u8] {
            // SAFETY: The caller promises that the bytes are readable.
            unsafe { ak::slice_from_raw_parts(self.data, self.length) }
        }

        /// # Safety
        /// The bytes must be readable, or the length zero.
        unsafe fn to_string(&self) -> String {
            // SAFETY: The caller promises that the bytes are readable.
            String::from_utf8_lossy(unsafe { self.as_slice() }).into_owned()
        }

        /// Interprets the bytes as a path, which need not be UTF-8 on Unix.
        ///
        /// # Safety
        /// The bytes must be readable, or the length zero.
        unsafe fn to_path(&self) -> PathBuf {
            // SAFETY: The caller promises that the bytes are readable.
            let bytes = unsafe { self.as_slice() };
            #[cfg(unix)]
            {
                use std::os::unix::ffi::OsStrExt;
                PathBuf::from(std::ffi::OsStr::from_bytes(bytes))
            }
            #[cfg(not(unix))]
            {
                PathBuf::from(String::from_utf8_lossy(bytes).into_owned())
            }
        }
    }

    /// The native bytes of a path, for the C++ entry point.
    fn path_bytes(path: &Path) -> Vec<u8> {
        #[cfg(unix)]
        {
            use std::os::unix::ffi::OsStrExt;
            path.as_os_str().as_bytes().to_vec()
        }
        #[cfg(not(unix))]
        {
            path.to_string_lossy().into_owned().into_bytes()
        }
    }

    /// Guesses the MIME type of a file from its name, returning bytes that live as long as the process.
    type GuessMimeType = unsafe extern "C" fn(path: FfiBytes) -> FfiBytes;

    type ApplySandbox = unsafe extern "C" fn(
        context: *mut c_void,
        substituted_files: *const FfiBytes,
        substituted_file_count: usize,
        disk_cache_directory: *const FfiBytes,
    ) -> bool;

    /// What the service is started with. The C++ entry point declares the same structure.
    #[repr(C)]
    pub struct FfiOptions {
        certificate_path: FfiBytes,
        mach_server_name: FfiBytes,
        http_disk_cache_mode: FfiBytes,
        resource_map_path: FfiBytes,
        cache_path: FfiBytes,
        stats_log_directory: FfiBytes,
        is_test_mode: bool,
        curl_wakes_all_pending_transfers: bool,
        guess_mime_type: Option<GuessMimeType>,
        sample_allocators: Option<SampleAllocators>,
        apply_sandbox: Option<ApplySandbox>,
        sandbox_context: *mut c_void,
    }

    /// Confines the process to the files that the service needs.
    fn apply_sandbox(
        options: &FfiOptions,
        substituted_files: &[String],
        disk_cache_directory: Option<&[u8]>,
    ) -> Result<(), String> {
        let Some(apply_sandbox) = options.apply_sandbox else {
            return Ok(());
        };
        let substituted_files: Vec<FfiBytes> = substituted_files
            .iter()
            .map(|file| FfiBytes::lend(file.as_bytes()))
            .collect();
        let disk_cache_directory = disk_cache_directory.map(FfiBytes::lend);
        // SAFETY: The entry point gave a function to call with its context, and reads what it is lent during the call.
        let is_confined = unsafe {
            apply_sandbox(
                options.sandbox_context,
                substituted_files.as_ptr(),
                substituted_files.len(),
                disk_cache_directory
                    .as_ref()
                    .map_or(std::ptr::null(), std::ptr::from_ref),
            )
        };
        if is_confined {
            Ok(())
        } else {
            Err("could not apply the sandbox".to_owned())
        }
    }

    /// # Safety
    /// Everything that `ffi_options` lends must be readable.
    unsafe fn run(ffi_options: &FfiOptions) -> Result<(), String> {
        // NB: libcurl takes the path as raw bytes, so it is not converted to a string.
        // SAFETY: The caller promises that the bytes are readable.
        let certificate_path = unsafe { ffi_options.certificate_path.as_slice() }.to_vec();
        // SAFETY: The caller promises that the bytes are readable.
        let resource_map_path = unsafe { ffi_options.resource_map_path.to_path() };
        let resource_substitutions = (!resource_map_path.as_os_str().is_empty())
            .then(|| ResourceSubstitutionMap::load_from_file(&resource_map_path))
            .and_then(|map| {
                map.inspect_err(|error| {
                    ak::warnln!(
                        "Unable to load resource substitution map from '{}': {error}",
                        resource_map_path.display()
                    );
                })
                .ok()
            });
        let substituted_files = resource_substitutions
            .as_ref()
            .map(ResourceSubstitutionMap::file_paths)
            .unwrap_or_default();

        // SAFETY: The caller promises that the bytes are readable.
        let (http_disk_cache_mode, cache_path) = unsafe {
            (
                ffi_options.http_disk_cache_mode.to_string(),
                ffi_options.cache_path.to_path(),
            )
        };
        let disk_cache_mode = match http_disk_cache_mode.as_str() {
            "" | "disabled" => None,
            "enabled" => Some(DiskCacheMode::Normal),
            "testing" => Some(DiskCacheMode::Testing),
            _ => return Err("Unrecognized disk cache mode".to_owned()),
        };
        let disk_cache = disk_cache_mode.and_then(|mode| {
            crate::cubit_sqlite_vfs::register();
            // NB: The cache only defers work once the service is running, which is inside the runtime.
            let deferred_invoke = |function: Box<dyn FnOnce()>| {
                tokio::task::spawn_local(async move { function() });
            };
            DiskCache::create(mode, &cache_path, deferred_invoke)
                .inspect_err(|error| ak::warnln!("Unable to create disk cache: {error}"))
                .ok()
                .flatten()
        });
        let disk_cache_directory = disk_cache
            .as_ref()
            .map(|disk_cache| path_bytes(disk_cache.cache_directory()));

        // Alternative services are no longer persisted, so remove the file that older versions left behind.
        if !cache_path.as_os_str().is_empty() {
            let _ = std::fs::remove_file(cache_path.join("alt-svc-cache.txt"));
        }

        // SAFETY: The caller promises that the bytes are readable.
        let stats_log_directory = unsafe { ffi_options.stats_log_directory.to_string() };
        let stats_log = StatsLog::create(&stats_log_directory, "ladybird-net", ffi_options.sample_allocators)?;

        let guess_mime_type = ffi_options.guess_mime_type;
        let options = Options {
            stats_log,
            disk_cache,
            certificate_path: (!certificate_path.is_empty())
                .then(|| CString::new(certificate_path).ok())
                .flatten(),
            is_test_mode: ffi_options.is_test_mode,
            resource_substitutions,
            curl_wakes_all_pending_transfers: ffi_options.curl_wakes_all_pending_transfers,
            wait_for_cache_timeout: crate::request::WAIT_FOR_CACHE_TIMEOUT,
            maximum_wait_for_cache: crate::request::MAXIMUM_WAIT_FOR_CACHE,
            revalidation_stall_timeout: crate::request::REVALIDATION_STALL_TIMEOUT,
            response_body_filter_budget: Default::default(),
            guess_mime_type: Box::new(move |path| {
                let Some(guess_mime_type) = guess_mime_type else {
                    return "application/octet-stream".to_owned();
                };
                // SAFETY: The entry point gave a function that reads the path during the call, and returns bytes that
                //         stay readable.
                unsafe { guess_mime_type(FfiBytes::lend(path.as_bytes())).to_string() }
            }),
        };

        // SAFETY: No other thread is running yet, which is when libcurl may be initialized.
        if unsafe { curl_global_init(CURL_GLOBAL_DEFAULT) } != CURLE_OK {
            return Err("could not initialize libcurl".to_owned());
        }

        tls::initialize(options.certificate_path.is_some());

        // NB: The sandbox goes in before the runtime starts its threads.
        apply_sandbox(ffi_options, &substituted_files, disk_cache_directory.as_deref())?;

        // SAFETY: The caller promises that the bytes are readable.
        let mach_server_name = unsafe { ffi_options.mach_server_name.to_string() };
        let transport = take_over_transport(&mach_server_name)?;
        let runtime = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .map_err(|error| format!("could not start the runtime: {error}"))?;
        tokio::task::LocalSet::new().block_on(&runtime, server::run(transport, options));
        Ok(())
    }

    /// Runs the service until the UI process and every client have gone away, returning the process exit code.
    ///
    /// # Safety
    /// `options` must point to options whose bytes are readable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn request_server_run(options: *const FfiOptions) -> i32 {
        // SAFETY: The caller promises that the options and what they lend are readable.
        match unsafe { run(&*options) } {
            Ok(()) => 0,
            Err(error) => {
                ak::warnln!("RequestServer: {error}");
                ak::report_main_returned_error(&error);
                1
            }
        }
    }
}

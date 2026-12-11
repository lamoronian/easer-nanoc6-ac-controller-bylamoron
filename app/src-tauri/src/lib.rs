//! Easer NanoC6 AC Controller: the Tauri side of the PC app. The screens (Next.js, `app/src`) talk to the device only through
//! the commands in `commands` and the events `device://log`, `device://connection`, `device://notify`, `device://progress`
//! and `flash://progress`.
pub mod authoring;
pub mod commands;
pub mod flash;
pub mod models;
pub mod settings;
pub mod worker;

use authoring::CaptureBuffer;
use commands::AppState;
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tauri::{Manager, RunEvent};
use worker::{DeviceWorker, Event};

pub fn run() {
    tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .setup(|app| {
            let handle = app.handle().clone();
            let captured = CaptureBuffer::default();
            let seen = captured.clone();
            let worker = DeviceWorker::spawn_serial(Arc::new(move |event| {
                if let Event::Notify(n) = &event {
                    seen.observe(&n.method, &n.params);
                }
                commands::emit_event(&handle, event)
            }));
            let settings_dir = commands::settings_dir(app.handle())?;
            let bundled_models = commands::bundled_models_dir(app.handle());
            let bundled_firmware = commands::bundled_firmware_dir(app.handle());
            app.manage(AppState {
                worker,
                settings_dir,
                bundled_models,
                bundled_firmware,
                captured,
                work_lock: Arc::new(Mutex::new(())),
            });
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            commands::list_ports,
            commands::connect,
            commands::disconnect,
            commands::rpc_call,
            commands::room_call,
            commands::get_settings,
            commands::set_settings,
            commands::save_log,
            commands::connection_state,
            commands::pick_folder,
            commands::list_models,
            commands::add_model_folder,
            commands::remove_model_folder,
            commands::send_model,
            commands::pairing_code,
            commands::matter_status,
            commands::device_action,
            commands::check_folder,
            commands::check_all,
            commands::control_schema,
            commands::ac_get,
            commands::ac_set,
            commands::ac_send,
            commands::ac_command,
            commands::bundled_firmware,
            commands::flash_firmware,
            commands::work_new,
            commands::work_load,
            commands::work_list,
            commands::work_set_guide,
            commands::guide_steps,
            commands::capture_begin,
            commands::capture_renew,
            commands::capture_end,
            commands::work_add_capture,
            commands::work_remove_capture,
            commands::analyze,
            commands::suggest,
            commands::work_set_field,
            commands::work_remove_field,
            commands::draft,
            commands::check_draft,
            commands::trim_draft,
            commands::try_draft,
            commands::replay,
            commands::default_model_dir,
            commands::save_draft,
            commands::save_folder,
            commands::work_set_names,
        ])
        .build(tauri::generate_context!())
        .expect("error while building Easer NanoC6 AC Controller")
        .run(|app, event| {
            // A capture left running would keep the AC's own remote from working until it times out.
            if let RunEvent::Exit = event {
                if let Some(state) = app.try_state::<AppState>() {
                    state.worker.shutdown(Duration::from_secs(2));
                }
            }
        });
}

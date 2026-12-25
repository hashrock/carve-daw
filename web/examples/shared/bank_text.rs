use std::path::Path;

/// UTF-8, or else the Shift_JIS of Windows' UTAU, which the page's browser reads
/// and here the system's iconv does.
pub fn text_of(path: &Path) -> String {
    let bytes = std::fs::read(path).unwrap_or_default();
    String::from_utf8(bytes).unwrap_or_else(|_| {
        let read = std::process::Command::new("iconv").args(["-c", "-f", "CP932", "-t", "UTF-8"]).arg(path).output();
        read.map(|o| String::from_utf8_lossy(&o.stdout).into_owned()).unwrap_or_default()
    })
}

/// A voicebank's text as the page reads it (www/voicebank.js): the folder's own
/// oto.ini, its subfolders', and theirs.
pub fn bank_text(folder: &Path) -> std::io::Result<String> {
    let read = |path: &Path| path.is_file().then(|| text_of(path)).unwrap_or_default();
    let inside = |folder: &Path| -> std::io::Result<Vec<_>> {
        let mut folders: Vec<_> = std::fs::read_dir(folder)?.filter_map(|e| Some(e.ok()?.path())).filter(|p| p.is_dir()).collect();
        folders.sort();
        Ok(folders)
    };
    let mut folders = vec![folder.to_path_buf()];
    for sub in inside(folder)? {
        folders.push(sub.clone());
        folders.extend(inside(&sub)?);
    }
    let otos: Vec<_> = folders
        .iter()
        .filter(|f| f.join("oto.ini").is_file())
        .map(|f| (f.strip_prefix(folder).unwrap().to_str().unwrap(), read(&f.join("oto.ini"))))
        .collect();
    Ok(serde_json::json!({ "otos": otos, "prefixMap": read(&folder.join("prefix.map")), "characterYaml": read(&folder.join("character.yaml")) }).to_string())
}

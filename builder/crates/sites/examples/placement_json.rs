//! (relink) The build's hook sites read, resolved and placed over an image, as `longshot-builder dev sites` does, written
//! as JSON for nx2's C lift (nx2/sites.py), which writes each site's hook into the lifted C:
//!
//! `cargo run -p sites --example placement_json -- --image <work>/sa/image --tables <repo>/game --out <file>`
//!
//! The placement is this crate's own (its reader, its resolution, its checks); nx2 checks it again against its own
//! functions (their holders, the instruction's kind) before it writes anything. Exits 1 when a site does not resolve or
//! does not fit, naming it, as the lift would stop.

use sites::{Hook, Placed, Point, RegClass};
use std::path::PathBuf;
use std::process::ExitCode;

fn class(c: RegClass) -> &'static str {
    match c {
        RegClass::X => "x",
        RegClass::W => "w",
        RegClass::S => "s",
        RegClass::D => "d",
    }
}

fn site(p: &Placed) -> serde_json::Value {
    use serde_json::json;
    let point = match p.point {
        Point::Entry { can_return } => json!({"form": "entry", "can_return": can_return}),
        Point::Return => json!({"form": "return"}),
        Point::Wrap => json!({"form": "wrap"}),
        Point::After { pc } => json!({"form": "after", "pc": pc}),
        Point::Before { pc } => json!({"form": "before", "pc": pc}),
        Point::Replace { pc, callee } => json!({"form": "replace", "pc": pc, "callee": callee}),
        Point::Branch { pc } => json!({"form": "branch", "pc": pc}),
        Point::Allow { pc } => json!({"form": "allow", "pc": pc}),
        Point::Jump { pc, to } => json!({"form": "jump", "pc": pc, "to": to}),
    };
    let hook = match &p.hook {
        Hook::Callback => json!({"kind": "callback"}),
        Hook::Rule { rule, value, symbol } => json!({
            "kind": "rule", "rule": rule.name(), "value": value, "symbol": symbol,
            "readers": sites::table_readers(value),
        }),
        Hook::Wrapper { host } => json!({"kind": "wrapper", "host": host}),
    };
    let args: Vec<serde_json::Value> = p
        .args
        .iter()
        .map(|a| json!({"class": class(a.class), "reg": a.reg, "name": a.name}))
        .collect();
    json!({
        "name": p.name, "ident": p.ident, "entry": p.entry, "point": point, "hook": hook, "args": args,
        "holders": p.holders,
    })
}

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let (mut image, mut tables, mut out) = (None, None, None);
    let mut it = args.iter();
    while let Some(a) = it.next() {
        let slot = match a.as_str() {
            "--image" => &mut image,
            "--tables" => &mut tables,
            "--out" => &mut out,
            other => {
                eprintln!("placement_json: unknown argument {other:?}");
                return ExitCode::from(2);
            }
        };
        *slot = it.next().map(PathBuf::from);
    }
    let (Some(image_dir), Some(tables), Some(out)) = (image, tables, out) else {
        eprintln!("usage: placement_json --image <dir> --tables <game> --out <file>");
        return ExitCode::from(2);
    };
    let image = match image::Image::load(&image_dir) {
        Ok(i) => i,
        Err(e) => {
            eprintln!("placement_json: {}: {e}", image_dir.display());
            return ExitCode::FAILURE;
        }
    };
    let inputs = match cfg::entries::inputs(&image) {
        Ok(i) => i,
        Err(e) => {
            eprintln!("placement_json: the image's modules: {e}");
            return ExitCode::FAILURE;
        }
    };
    let mut d = cfg::Discovery::new(&image, inputs);
    d.run();
    let plan = d.plan(&image_dir.join("image.bin"));
    let tables = sites::Tables::new(&tables);
    let placement = match sites::apply(&tables, &image, &plan) {
        Ok(Some((_, placement))) => placement,
        Ok(None) => {
            eprintln!("placement_json: no site table for this build");
            return ExitCode::FAILURE;
        }
        Err(e) => {
            eprintln!("{e}");
            return ExitCode::FAILURE;
        }
    };
    let named = match sites::named(&tables, &image, &plan) {
        Ok(n) => n,
        Err(e) => {
            eprintln!("{e}");
            return ExitCode::FAILURE;
        }
    };
    let labels: serde_json::Map<String, serde_json::Value> = placement
        .labels
        .iter()
        .map(|(h, l)| (h.to_string(), serde_json::json!(l.iter().collect::<Vec<_>>())))
        .collect();
    let doc = serde_json::json!({
        "sites": placement.sites.iter().map(site).collect::<Vec<_>>(),
        "labels": labels,
        "log": placement.log,
        "named": named.iter().map(|n| format!("{n:?}")).collect::<Vec<_>>(),
    });
    if let Err(e) = std::fs::write(&out, serde_json::to_string_pretty(&doc).unwrap_or_default()) {
        eprintln!("placement_json: {}: {e}", out.display());
        return ExitCode::FAILURE;
    }
    for line in &placement.log {
        println!("{line}");
    }
    println!("sites: {} placed, {} named", placement.sites.len(), named.len());
    ExitCode::SUCCESS
}

#!/usr/bin/env node
// Replaces the ammonium sensor with an ESTIMATED alkalinity value.
// Usage: node apply_patch.mjs [path-to-project-folder]
// All-or-nothing: if any expected code is missing, no file is changed.
import fs from 'node:fs';
import path from 'node:path';

const FW = 'esp32_water_quality.ino/esp32_water_quality.ino.ino';
const FILES = [FW, 'server/main.py', 'server/database.py', 'static/index.html'];

const arg = process.argv[2] ?? '.';
const root = [arg, path.join(arg, 'updated_sensors-main')]
  .find((dir) => FILES.every((f) => fs.existsSync(path.join(dir, f))));
if (!root) fail(`Project files not found in "${path.resolve(arg)}". Pass the folder that contains server/ and static/.`);

function fail(message) {
  console.error(`ERROR: ${message}\nNothing was changed.`);
  process.exit(1);
}

// Each edit is [mode, anchor, text]. The anchor must occur exactly once.
const after = (anchor, text) => ['after', anchor, text];
const swap = (anchor, text) => ['swap', anchor, text];

const PATCHES = {
  [FW]: [
    after('  float turbidity = 0.0;\n', '  float alkalinity_est = -1.0;\n'),
    after('  return constrain(tds_raw, 0.0, 50000.0);\n}\n', `
// ========== Alkalinity ESTIMATE (not a measurement) ==========
// mg/L as CaCO3, assuming brackish water that behaves like diluted seawater
// (about 115 mg/L at 35000 ppm). To calibrate to your water, measure with an
// alkalinity test kit and set ALK_PER_TDS = kit result / TDS reading.
const float ALK_PER_TDS = 115.0 / 35000.0;

float estimateAlkalinity() {
  if (!sensors.tds_ok || !sensors.ph_ok || !sensors.temp_ok || !tds_calibrated) return -1.0;
  if (sensors.ph_value <= 4.5) return 0.0;  // no alkalinity left below pH 4.5
  return sensors.tds_value * ALK_PER_TDS;
}
`),
    after('  sensors.turbidity = readTurbidity();\n', '  sensors.alkalinity_est = estimateAlkalinity();\n'),
    after('  json += "\\"turbidity\\":" + String(sensors.turbidity_ok ? sensors.turbidity : -1, 0) + ",";\n',
      '  json += "\\"alkalinity_est\\":" + String(sensors.alkalinity_est, 1) + ",";\n'),
  ],
  'server/main.py': [
    swap("'ammonium': -1", "'alkalinity_est': -1"),
  ],
  'server/database.py': [
    swap('        ammonium REAL,\n', '        alkalinity_est REAL,\n'),
    // Existing databases keep their old table, so add the new column to it.
    after("        water_percent REAL\n    )''')\n", `
    columns = [row[1] for row in c.execute('PRAGMA table_info(test_records)')]
    if 'alkalinity_est' not in columns:
        c.execute('ALTER TABLE test_records ADD COLUMN alkalinity_est REAL')
`),
    swap('turbidity, ammonium, weight, water_level_cm, water_percent)', 'turbidity, alkalinity_est, weight, water_level_cm, water_percent)'),
    swap("data.get('ammonium', 0)", "data.get('alkalinity_est', -1)"),
    swap('turbidity, ammonium, weight, water_level_cm\n', 'turbidity, alkalinity_est, weight, water_level_cm\n'),
    swap("'ammonium': row[6]", "'alkalinity_est': row[6]"),
  ],
  'static/index.html': [
    swap('<h5>🧪 Ammonium</h5>', '<h5>⚗️ Alkalinity (est.)</h5>'),
    swap(`id="nh4Val">--</div>
                        <small>mg/L</small>`, `id="alkVal">--</div>
                        <small>mg/L as CaCO₃, estimated</small>`),
    swap(`            // Ammonium
            if (data.ammonium === -1) {
                document.getElementById('nh4Val').innerHTML = '--';
                document.getElementById('nh4Val').className = 'sensor-value sensor-value--';
            } else {
                document.getElementById('nh4Val').innerHTML = data.ammonium.toFixed(2);
                document.getElementById('nh4Val').className = 'sensor-value';
            }`, `            // Alkalinity (estimated)
            if (data.alkalinity_est == null || data.alkalinity_est === -1) {
                document.getElementById('alkVal').innerHTML = '--';
                document.getElementById('alkVal').className = 'sensor-value sensor-value--';
            } else {
                document.getElementById('alkVal').innerHTML = data.alkalinity_est.toFixed(0);
                document.getElementById('alkVal').className = 'sensor-value';
            }`),
    swap('<th>NH₄⁺ (mg/L)</th>', '<th>Alk. est. (mg/L)</th>'),
    swap("let nh4Val = rec.ammonium === -1 ? '--' : rec.ammonium.toFixed(2);",
      "let alkVal = rec.alkalinity_est == null || rec.alkalinity_est === -1 ? '--' : rec.alkalinity_est.toFixed(0);"),
    swap('<td>${nh4Val}</td>', '<td>${alkVal}</td>'),
  ],
};

const pending = [];
for (const file of FILES) {
  const full = path.join(root, file);
  const original = fs.readFileSync(full, 'utf8');
  const crlf = original.includes('\r\n');
  let code = original.replace(/\r\n/g, '\n');

  if (file === FW && /ammoni|modbus|rs485/i.test(code)) {
    fail(`${file} still has ammonium/RS485 code. Use the cleaned .ino first.`);
  }
  if (code.includes('alkalinity_est')) {
    console.log(`skip     ${file} (already patched)`);
    continue;
  }
  for (const [mode, anchor, text] of PATCHES[file]) {
    const parts = code.split(anchor);
    if (parts.length !== 2) {
      fail(`${file}: expected one match, found ${parts.length - 1}, for: ${anchor.trim().split('\n')[0]}`);
    }
    code = parts.join(mode === 'after' ? anchor + text : text);
  }
  pending.push({ file, full, code: crlf ? code.replace(/\n/g, '\r\n') : code });
}

for (const { file, full, code } of pending) {
  fs.copyFileSync(full, `${full}.bak`);
  fs.writeFileSync(full, code);
  console.log(`patched  ${file} (backup: ${path.basename(full)}.bak)`);
}
console.log('Done.');

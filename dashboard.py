"""
LANDSLIDE EWS - Dashboard Backend
----------------------------------
Reads Serial output from Arduino over USB:
  - Every 500ms "Risk=..." lines  -> updates live dashboard cards immediately
  - Every 60s   "DATA,..." lines  -> saves a row to the SQLite database

Serves web dashboard at http://localhost:8080
"""

import sqlite3
import threading
import time
import serial
import serial.tools.list_ports
from datetime import datetime
from flask import Flask, jsonify, render_template_string
import io
import csv as csvlib

# =====================================================================
#  CONFIGURATION
# =====================================================================
SERIAL_PORT = None    # None = auto-detect. Or set e.g. '/dev/cu.usbmodem141011'
BAUD_RATE   = 9600
DB_FILE     = "landslide_ews.db"

# =====================================================================
#  DATABASE
# =====================================================================
def init_db():
    conn = sqlite3.connect(DB_FILE)
    c = conn.cursor()
    c.execute("""
        CREATE TABLE IF NOT EXISTS readings (
            id        INTEGER PRIMARY KEY AUTOINCREMENT,
            timestamp TEXT NOT NULL,
            moisture  INTEGER,
            rain      INTEGER,
            tilt      REAL,
            vibration TEXT,
            score     INTEGER,
            risk      TEXT
        )""")
    c.execute("""
        CREATE TABLE IF NOT EXISTS alerts (
            id         INTEGER PRIMARY KEY AUTOINCREMENT,
            timestamp  TEXT NOT NULL,
            from_stage TEXT,
            to_stage   TEXT,
            moisture   INTEGER,
            rain       INTEGER,
            tilt       REAL,
            vibration  TEXT,
            score      INTEGER
        )""")
    conn.commit()
    conn.close()

def save_reading(moisture, rain, tilt, vibration, score, risk):
    conn = sqlite3.connect(DB_FILE)
    conn.execute("""
        INSERT INTO readings (timestamp,moisture,rain,tilt,vibration,score,risk)
        VALUES (?,?,?,?,?,?,?)""",
        (now(), moisture, rain, tilt, vibration, score, risk))
    conn.commit()
    conn.close()

def save_alert(from_stage, to_stage, moisture, rain, tilt, vibration, score):
    conn = sqlite3.connect(DB_FILE)
    conn.execute("""
        INSERT INTO alerts (timestamp,from_stage,to_stage,moisture,rain,tilt,vibration,score)
        VALUES (?,?,?,?,?,?,?,?)""",
        (now(), from_stage, to_stage, moisture, rain, tilt, vibration, score))
    conn.commit()
    conn.close()

def now():
    return datetime.now().strftime("%Y-%m-%d %H:%M:%S")

# =====================================================================
#  LIVE STATE  (shared between serial thread and Flask)
# =====================================================================
live = {
    "moisture": 0, "rain": 0, "tilt": 0.0,
    "vibration": "NO", "score": 0, "risk": "SAFE",
    "last_update": "Waiting for Arduino...",
    "last_stage": "SAFE",
    "connected": False
}
live_lock = threading.Lock()

# =====================================================================
#  SERIAL READER  (runs in background thread, auto-reconnects)
# =====================================================================
def find_port():
    if SERIAL_PORT:
        return SERIAL_PORT
    for p in serial.tools.list_ports.comports():
        d = p.device.lower()
        if any(x in d for x in ["usbmodem", "usbserial", "wchusbserial", "ch340"]):
            print(f"Auto-detected port: {p.device}")
            return p.device
    return None

def parse_live_line(line):
    """
    Parse the every-500ms status line from Arduino.
    Format: Risk=WATCH (score 2)  Moisture=76%  Rain=0%  Tilt=0.2deg  Vib=NO
    Returns dict or None if parse fails.
    """
    try:
        def get(key, line, strip=""):
            idx = line.find(key + "=")
            if idx == -1: return None
            val = line[idx + len(key) + 1:].split()[0]
            for s in strip: val = val.replace(s, "")
            return val

        risk_raw = get("Risk", line)
        if not risk_raw: return None
        risk     = risk_raw.split("(")[0].strip()

        moisture = int(get("Moisture", line, strip=["%"]))
        rain     = int(get("Rain",     line, strip=["%"]))
        tilt     = float(get("Tilt",   line, strip=["deg"]))
        vib      = "YES" if "Vib=YES" in line else "NO"

        # Extract score from "(score N)"
        si = line.find("score ")
        ei = line.find(")", si) if si != -1 else -1
        score = int(line[si+6:ei]) if si != -1 and ei != -1 else 0

        return {"risk": risk, "moisture": moisture, "rain": rain,
                "tilt": tilt, "vibration": vib, "score": score}
    except Exception:
        return None

def parse_data_line(line):
    """
    Parse the every-60s DATA line.
    Format: DATA,moisture,rain,tilt,vibration,score,risk
    Returns dict or None.
    """
    try:
        parts = line.split(",")
        if len(parts) != 7: return None
        _, moisture, rain, tilt, vibration, score, risk = parts
        return {
            "moisture":  int(moisture),
            "rain":      int(rain),
            "tilt":      float(tilt),
            "vibration": vibration.strip(),
            "score":     int(score),
            "risk":      risk.strip()
        }
    except Exception:
        return None

def serial_reader():
    while True:
        port = find_port()
        if not port:
            print("No Arduino detected. Retrying in 5s...")
            with live_lock:
                live["connected"] = False
                live["last_update"] = "Arduino not connected"
            time.sleep(5)
            continue

        try:
            ser = serial.Serial(port, BAUD_RATE, timeout=2)
            print(f"Connected to Arduino on {port}")
            with live_lock:
                live["connected"] = True

            while True:
                raw = ser.readline()
                if not raw:
                    continue
                line = raw.decode("utf-8", errors="ignore").strip()
                if not line:
                    continue

                print(f"[Arduino] {line}")

                # --- Live status line (every 500ms) ---
                if line.startswith("Risk="):
                    parsed = parse_live_line(line)
                    if parsed:
                        with live_lock:
                            prev = live["last_stage"]
                            # Detect stage change for alert log
                            if parsed["risk"] != prev:
                                save_alert(
                                    prev, parsed["risk"],
                                    parsed["moisture"], parsed["rain"],
                                    parsed["tilt"],     parsed["vibration"],
                                    parsed["score"]
                                )
                                live["last_stage"] = parsed["risk"]
                            live.update({
                                "moisture":    parsed["moisture"],
                                "rain":        parsed["rain"],
                                "tilt":        parsed["tilt"],
                                "vibration":   parsed["vibration"],
                                "score":       parsed["score"],
                                "risk":        parsed["risk"],
                                "last_update": now()
                            })

                # --- 60-second database log line ---
                elif line.startswith("DATA,"):
                    parsed = parse_data_line(line)
                    if parsed:
                        save_reading(
                            parsed["moisture"], parsed["rain"],
                            parsed["tilt"],     parsed["vibration"],
                            parsed["score"],    parsed["risk"]
                        )
                        print(f"  -> Saved to database: {parsed['risk']}")

        except serial.SerialException as e:
            print(f"Serial connection lost: {e}. Reconnecting in 3s...")
            with live_lock:
                live["connected"] = False
                live["last_update"] = "Arduino disconnected - reconnecting..."
            time.sleep(3)

# =====================================================================
#  FLASK DASHBOARD
# =====================================================================
app = Flask(__name__)

DASHBOARD_HTML = """
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<meta http-equiv="refresh" content="3">
<title>Landslide EWS Dashboard</title>
<style>
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body { font-family: Arial, sans-serif; background: #1a1a2e; color: #eee; padding: 20px; }
  h1   { text-align: center; font-size: 1.6em; color: #fff; margin-bottom: 4px; }
  .sub { text-align: center; color: #aaa; font-size: 0.9em; margin-bottom: 6px; }
  .conn {
    text-align: center; font-size: 0.8em; margin-bottom: 18px;
    color: {% if data.connected %}#66bb6a{% else %}#ef5350{% endif %};
  }

  .risk-banner {
    text-align: center; padding: 22px; border-radius: 14px;
    margin-bottom: 18px; font-size: 2.2em; font-weight: bold; letter-spacing: 4px;
  }
  .risk-SAFE    { background: #1b5e20; color: #a5d6a7; }
  .risk-WATCH   { background: #bf360c; color: #ffe0b2; }
  .risk-WARNING { background: #e65100; color: #fff3e0; }
  .risk-DANGER  { background: #b71c1c; color: #ffcdd2;
                  animation: pulse 0.7s infinite alternate; }
  @keyframes pulse { from {opacity:1} to {opacity:0.55} }

  .cards { display: grid; grid-template-columns: repeat(2,1fr); gap: 12px; margin-bottom: 18px; }
  .card  { background: #16213e; border-radius: 12px; padding: 16px; border-left: 5px solid #333; }
  .card.active { border-left-color: #ef5350; }
  .card h3  { font-size: 0.8em; color: #90caf9; text-transform: uppercase; margin-bottom: 8px; }
  .card .val{ font-size: 2em; font-weight: bold; color: #fff; }
  .bar-bg   { background: #2a2a4a; border-radius: 4px; height: 8px; margin-top: 8px; }
  .bar      { height: 8px; border-radius: 4px; background: #42a5f5; transition: width 0.4s; }
  .bar.hi   { background: #ef5350; }
  .st       { font-size: 0.78em; margin-top: 6px; }
  .ok  { color: #66bb6a; }
  .bad { color: #ef5350; }

  .score-box { background:#16213e; border-radius:12px; padding:14px;
               text-align:center; margin-bottom:18px; }
  .score-box h3 { color:#aaa; font-size:0.8em; text-transform:uppercase; margin-bottom:6px; }
  .score-val { font-size:2.8em; font-weight:bold; color:#fff; }
  .score-sub { color:#aaa; font-size:0.8em; margin-top:4px; }

  .section  { background:#16213e; border-radius:12px; padding:14px; margin-bottom:14px; }
  .section h2 { font-size:0.9em; color:#90caf9; text-transform:uppercase; margin-bottom:10px; }
  table { width:100%; border-collapse:collapse; font-size:0.8em; }
  th { background:#0f3460; padding:8px; text-align:left; color:#90caf9; }
  td { padding:6px 8px; border-bottom:1px solid #1e3a5f; }
  tr:last-child td { border-bottom:none; }

  .badge { display:inline-block; padding:2px 9px; border-radius:9px;
           font-weight:bold; font-size:0.82em; }
  .b-SAFE    { background:#1b5e20; color:#a5d6a7; }
  .b-WATCH   { background:#bf360c; color:#ffe0b2; }
  .b-WARNING { background:#e65100; color:#fff3e0; }
  .b-DANGER  { background:#b71c1c; color:#ffcdd2; }

  .export-btn { display:inline-block; margin-top:10px; padding:7px 16px;
                background:#0f3460; color:#90caf9; border-radius:8px;
                text-decoration:none; font-size:0.82em; }
  .footer { text-align:center; color:#555; font-size:0.78em; margin-top:16px; }
</style>
</head>
<body>

<h1>🌍 Landslide Early Warning System</h1>
<p class="sub">Practical Skills Project - Group 35 </p>
<p class="conn">
  {% if data.connected %}● Arduino connected{% else %}● Arduino not connected{% endif %}
  &nbsp;|&nbsp; Last update: {{ data.last_update }}
</p>

<div class="risk-banner risk-{{ data.risk }}">
  {{ data.risk }} &nbsp;|&nbsp; Score: {{ data.score }}
</div>

<div class="cards">

  <div class="card {% if data.moisture >= 70 %}active{% endif %}">
    <h3>🌱 Soil Moisture</h3>
    <div class="val">{{ data.moisture }}%</div>
    <div class="bar-bg">
      <div class="bar {% if data.moisture >= 70 %}hi{% endif %}"
           style="width:{{ data.moisture }}%"></div>
    </div>
    <div class="st {% if data.moisture >= 70 %}bad{% else %}ok{% endif %}">
      {% if data.moisture >= 70 %}⚠ Saturated — threshold crossed (≥70%)
      {% else %}✓ Normal — threshold: 70%{% endif %}
    </div>
  </div>

  <div class="card {% if data.rain >= 60 %}active{% endif %}">
    <h3>🌧 Rainfall Intensity</h3>
    <div class="val">{{ data.rain }}%</div>
    <div class="bar-bg">
      <div class="bar {% if data.rain >= 60 %}hi{% endif %}"
           style="width:{{ data.rain }}%"></div>
    </div>
    <div class="st {% if data.rain >= 60 %}bad{% else %}ok{% endif %}">
      {% if data.rain >= 60 %}⚠ Heavy rain — threshold crossed (≥60%)
      {% else %}✓ Normal — threshold: 60%{% endif %}
    </div>
  </div>

  <div class="card {% if data.tilt >= 10 %}active{% endif %}">
    <h3>📐 Ground Tilt</h3>
    <div class="val">{{ data.tilt }}°</div>
    <div class="bar-bg">
      <div class="bar {% if data.tilt >= 10 %}hi{% endif %}"
           style="width:{{ [data.tilt * 3, 100]|min }}%"></div>
    </div>
    <div class="st {% if data.tilt >= 10 %}bad{% else %}ok{% endif %}">
      {% if data.tilt >= 10 %}⚠ Ground moving — threshold crossed (≥10°)
      {% else %}✓ Stable — threshold: 10°{% endif %}
    </div>
  </div>

  <div class="card {% if data.vibration == 'YES' %}active{% endif %}">
    <h3>📳 Vibration</h3>
    <div class="val">{{ data.vibration }}</div>
    <div class="bar-bg">
      <div class="bar {% if data.vibration == 'YES' %}hi{% endif %}"
           style="width:{% if data.vibration == 'YES' %}100{% else %}0{% endif %}%"></div>
    </div>
    <div class="st {% if data.vibration == 'YES' %}bad{% else %}ok{% endif %}">
      {% if data.vibration == 'YES' %}⚠ Sustained ground movement detected
      {% else %}✓ No significant vibration{% endif %}
    </div>
  </div>

</div>

<div class="score-box">
  <h3>Weighted Fusion Score</h3>
  <div class="score-val">{{ data.score }}</div>
  <div class="score-sub">
    Rain(×1) + Moisture(×2) + Tilt(×3) + Vibration(×3)
    &nbsp;|&nbsp; 0=Safe &middot; 1–2=Watch &middot; 3–4=Warning &middot; 5+=Danger
  </div>
</div>

<div class="section">
  <h2>📋 Recent Readings (last 20 &mdash; stored every 60 seconds)</h2>
  <table>
    <tr>
      <th>Timestamp</th><th>Moisture</th><th>Rain</th>
      <th>Tilt</th><th>Vibration</th><th>Score</th><th>Risk</th>
    </tr>
    {% for row in readings %}
    <tr>
      <td>{{ row[1] }}</td>
      <td>{{ row[2] }}%</td>
      <td>{{ row[3] }}%</td>
      <td>{{ row[4] }}°</td>
      <td>{{ row[5] }}</td>
      <td>{{ row[6] }}</td>
      <td><span class="badge b-{{ row[7] }}">{{ row[7] }}</span></td>
    </tr>
    {% else %}
    <tr><td colspan="7" style="color:#666;text-align:center;padding:12px">
      No readings yet — first entry appears after 60 seconds of connection.
    </td></tr>
    {% endfor %}
  </table>
  <a class="export-btn" href="/export">⬇ Export CSV</a>
</div>

<div class="section">
  <h2>🚨 Alert Log (every stage change)</h2>
  <table>
    <tr>
      <th>Timestamp</th><th>From</th><th>To</th>
      <th>Moisture</th><th>Rain</th><th>Tilt</th><th>Score</th>
    </tr>
    {% for row in alerts %}
    <tr>
      <td>{{ row[1] }}</td>
      <td><span class="badge b-{{ row[2] }}">{{ row[2] }}</span></td>
      <td><span class="badge b-{{ row[3] }}">{{ row[3] }}</span></td>
      <td>{{ row[4] }}%</td>
      <td>{{ row[5] }}%</td>
      <td>{{ row[6] }}°</td>
      <td>{{ row[8] }}</td>
    </tr>
    {% else %}
    <tr><td colspan="7" style="color:#666;text-align:center;padding:12px">
      No stage changes recorded yet.
    </td></tr>
    {% endfor %}
  </table>
</div>

<div class="footer">
  Auto-refreshes every 3 seconds &nbsp;|&nbsp;
  Database: {{ db_count }} readings stored
</div>

</body>
</html>
"""

@app.route("/")
def dashboard():
    conn = sqlite3.connect(DB_FILE)
    c = conn.cursor()
    c.execute("SELECT * FROM readings ORDER BY id DESC LIMIT 20")
    readings = c.fetchall()
    c.execute("SELECT * FROM alerts ORDER BY id DESC LIMIT 15")
    alerts = c.fetchall()
    c.execute("SELECT COUNT(*) FROM readings")
    db_count = c.fetchone()[0]
    conn.close()
    with live_lock:
        data = dict(live)
    return render_template_string(
        DASHBOARD_HTML, data=data,
        readings=readings, alerts=alerts, db_count=db_count)

@app.route("/api/live")
def api_live():
    with live_lock:
        return jsonify(live)

@app.route("/export")
def export_csv():
    conn = sqlite3.connect(DB_FILE)
    rows = conn.execute("SELECT * FROM readings ORDER BY id").fetchall()
    conn.close()
    output = io.StringIO()
    writer = csvlib.writer(output)
    writer.writerow(["ID","Timestamp","Moisture%","Rain%",
                     "Tilt_deg","Vibration","Score","Risk"])
    writer.writerows(rows)
    output.seek(0)
    return app.response_class(
        output.getvalue(),
        mimetype="text/csv",
        headers={"Content-Disposition":
                 "attachment; filename=landslide_ews_data.csv"})

# =====================================================================
#  MAIN
# =====================================================================
if __name__ == "__main__":
    init_db()
    t = threading.Thread(target=serial_reader, daemon=True)
    t.start()
    print("Dashboard running at http://localhost:8080")
    app.run(host="0.0.0.0", port=8080, debug=False)
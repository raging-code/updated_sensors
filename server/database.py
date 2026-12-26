import sqlite3
from datetime import datetime
from config import DB_FILE

# Creates the table, and upgrades older databases that lack alkalinity_est
def init_db():
    conn = sqlite3.connect(DB_FILE)
    c = conn.cursor()
    

    c.execute('''CREATE TABLE IF NOT EXISTS test_records (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        timestamp DATETIME,
        do_value REAL,
        temperature REAL,
        compensated_do REAL,
        ph_value REAL,
        tds_value REAL,
        turbidity REAL,
        alkalinity_est REAL,
        weight REAL,
        water_level_cm REAL,
        water_percent REAL
    )''')

    columns = [row[1] for row in c.execute('PRAGMA table_info(test_records)')]
    if 'alkalinity_est' not in columns:
        c.execute('ALTER TABLE test_records ADD COLUMN alkalinity_est REAL')
    
    conn.commit()
    conn.close()
    print("Database initialized")

# Stores one set of readings with the current time
def save_test_record(data):
    conn = sqlite3.connect(DB_FILE)
    c = conn.cursor()
    timestamp = datetime.now().isoformat()
    
    c.execute('''INSERT INTO test_records 
        (timestamp, do_value, temperature, compensated_do, ph_value, 
         tds_value, turbidity, alkalinity_est, weight, water_level_cm, water_percent)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)''',
        (timestamp, data.get('do', 0), data.get('temperature', 0),
         data.get('compensated_do', 0), data.get('ph', 0),
         data.get('tds', 0), data.get('turbidity', 0),
         data.get('alkalinity_est', -1), data.get('weight', 0),
         data.get('water_level', 0), data.get('water_percent', 0)))
    
    conn.commit()
    conn.close()

# Returns the newest 5 rows as dictionaries for the dashboard
def get_last_5_records():
    conn = sqlite3.connect(DB_FILE)
    c = conn.cursor()
    c.execute('''SELECT timestamp, do_value, temperature, ph_value, 
                        tds_value, turbidity, alkalinity_est, weight, water_level_cm
                 FROM test_records ORDER BY timestamp DESC LIMIT 5''')
    rows = c.fetchall()
    conn.close()
    
    records = []
    for row in rows:
        records.append({
            'timestamp': row[0],
            'do': row[1],
            'temperature': row[2],
            'ph': row[3],
            'tds': row[4],
            'turbidity': row[5],
            'alkalinity_est': row[6],
            'weight': row[7],
            'water_level': row[8]
        })
    return records
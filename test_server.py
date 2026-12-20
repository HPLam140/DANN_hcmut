"""Run with python test_server.py. Only uses loopback and temporary files."""
import csv
import http.client
import json
import tempfile
import threading
import unittest
from pathlib import Path
import server

GOOD = dict(reading_id="1a"*16, gateway_id="gw-01", node_id="node-01",
            sensor="DHT11", sensor_ok=True, temp_c=27.5, rh_pct=71, rssi_dbm=-82.25,
            snr_db=7.5, trigger="requested", led_on=True, sequence=3, node_boot=4294967295,
            received_at_utc="2026-12-20T10:45:00Z")


class TestFarm(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.path = Path(work.name)/"farm.db"
        self.http = server.listener(server.LOCAL, 0, server.Store(self.path), "test")
        threading.Thread(target=self.http.serve_forever, args=(0.02,), daemon=True).start()
        self.addCleanup(self.http.server_close)
        self.addCleanup(self.http.shutdown)

    def call(self, data=None, key="test", path=server.API, source="127.0.0.1", ui=True):
        con = http.client.HTTPConnection(server.LOCAL, self.http.server_port, timeout=3,
                                         source_address=(source,0))
        body = json.dumps(data) if isinstance(data, dict) else data
        con.request("GET" if data is None else "POST", path, body,
                    {"Content-Type":"application/json", "Authorization":"Bearer "+key,"X-FarmLAN":"dashboard" if ui else ""})
        res = con.getresponse()
        raw = res.read().decode()
        con.close()
        return res.status, raw

    def test_duplicate_and_conflict(self):
        code, msg = self.call(GOOD)
        self.assertEqual((code, json.loads(msg)), (201,{"status":"saved","reading_id":GOOD["reading_id"]}))
        self.assertEqual(self.call(GOOD)[0], 200)
        self.assertEqual(self.call(dict(GOOD, temp_c=31))[0], 409)
        self.assertEqual(server.Store(self.path).recent()["total"], 1)
        self.assertEqual(json.loads(self.call()[1])["rows"][0]["temp_c"], 27.5)

    def test_no_ntp_and_failed_sensor(self):
        p = dict(GOOD,received_at_utc=None,received_uptime_ms=9000,trigger="periodic",
                 sensor_ok=False,temp_c=None,rh_pct=None)
        self.assertEqual(self.call(p)[0],201)
        rows = list(csv.DictReader(self.call(path="/readings.csv")[1].splitlines()))
        self.assertEqual(rows[0]["temp_c"],"")
        self.assertEqual(rows[0]["received_uptime_ms"],"9000")

    def test_reject_bad_data(self):
        self.assertEqual(self.call(GOOD, "wrong")[0],401)
        self.assertEqual(self.call("x"*4097)[0],413)
        for p in ["{",{},dict(GOOD,rh_pct=101),dict(GOOD,temp_c=float("nan")),
                  dict(GOOD,received_at_utc="today"),dict(GOOD,sequence=False)]:
            self.assertEqual(self.call(p)[0],400)
        self.assertEqual(json.loads(self.call()[1])["total"],0)

    def test_dashboard_and_health(self):
        self.assertIn("Sensor monitor",self.call(path="/")[1])
        self.assertTrue(json.loads(self.call(path="/health")[1])["ok"])
        self.assertEqual(self.call(path="/data/upload.key")[0],404)

    def test_config(self):
        base = self.path.parent
        (base/"GatewayPacket").mkdir()
        server.configure(base, "192.168.1.20",8000,"c"*48)
        self.assertIn("192.168.1.20",(base/"GatewayPacket/ServerConfig.h").read_text())
        self.assertTrue(server.is_lan("192.168.1.20"))
        self.assertFalse(server.is_lan("127.0.0.1"))

    def test_live_no_false_match(self):
        self.assertEqual(self.call({},path=server.REQUEST, ui=False)[0],403)
        code, raw=self.call({},path=server.REQUEST)
        self.assertEqual(code,202)
        job=json.loads(raw)
        self.assertEqual(json.loads(self.call({},path=server.REQUEST)[1]),job)
        poll={"gateway_id":"gw-01"}
        self.assertEqual(self.call(poll,key="incorrect",path=server.POLL)[0],401)
        self.assertEqual(self.call(dict(gateway_id="gw-02"),path=server.POLL)[0],403)
        cmd=json.loads(self.call(poll,path=server.POLL)[1])
        self.assertEqual(cmd,dict(command="READ_NOW",request_id=job["request_id"]))
        self.assertEqual(json.loads(self.call(poll,path=server.POLL)[1]),cmd)
        def state():
            return json.loads(self.call()[1])["live"]["request"]["state"]
        self.assertEqual(self.call(dict(GOOD,trigger="periodic"))[0],201)
        self.assertEqual(self.call(dict(GOOD,reading_id="ab"*16))[0],201)
        self.assertEqual(self.call(dict(GOOD,reading_id="7e"*16,request_id="e3"*16))[0],201)
        self.assertEqual(state(),"dispatched")
        self.assertEqual(self.call(dict(GOOD,request_id=cmd["request_id"]))[0],409)
        self.assertEqual(state(),"dispatched")
        match = dict(GOOD,reading_id="c1"*16,request_id=cmd["request_id"])
        self.assertEqual(self.call(dict(match,trigger="periodic"))[0],400)
        self.assertEqual(self.call(match)[0],201)
        self.assertEqual(self.call(match)[0],200)
        self.assertEqual(state(),"received")
        self.assertEqual(json.loads(self.call(poll,path=server.POLL)[1]),{"command":"none"})

    def test_expiration_and_failure(self):
        t = [1000]
        live = server.Live(lambda:t[0])
        first=live.request()
        self.assertEqual(live.poll()["command"],"READ_NOW")
        self.assertTrue(live.status()["online"])
        t[0]+=35
        self.assertFalse(live.status()["online"])
        t[0]+=25
        self.assertEqual(live.poll()["command"],"none")
        self.assertEqual(live.status()["request"]["state"],"expired")
        new=live.request()
        self.assertNotEqual(new["request_id"],first["request_id"])
        live.poll()
        live.accept(dict(GOOD,request_id=first["request_id"]))
        self.assertEqual(live.status()["request"]["state"],"dispatched")
        self.assertEqual(live.poll(new["request_id"])["command"],"none")
        self.assertEqual(live.status()["request"]["state"],"failed")
        job=live.request()
        live.poll()
        live.accept(dict(GOOD,request_id=job["request_id"],sensor_ok=False,temp_c=None,rh_pct=None))
        self.assertEqual(live.status()["request"]["state"],"sensor_error")


    def soil_records(self):
        vectors=Path(__file__).parent/'tests'/'soil_vectors.jsonl'
        for seq,line in enumerate(vectors.read_text().splitlines(),1):
            d=dict(GOOD)
            del d["temp_c"], d["rh_pct"]
            d.update(json.loads(line),sequence=seq,reading_id=f"{seq:032x}")
            yield d

    def test_firmware_json(self):
        for d in self.soil_records():
            self.assertEqual(self.call(d)[0],201)
            self.assertEqual(self.call(d)[0],200)
        rows=list(csv.DictReader(self.call(path="/readings.csv")[1].splitlines()))
        self.assertEqual(len(rows),6)
        self.assertEqual(rows[0]["soil_temp_c"],"-2.5")
        self.assertEqual(rows[1]["ph"],"6.7")
        self.assertEqual(rows[3]["probe_status"],"no_reply")
        self.assertEqual(rows[3]["soil_temp_c"],"")
        self.assertEqual(rows[4]["ph"],"")
        self.assertEqual(rows[5]["profile"],"block100")

    def test_reject_inconsistent_soil(self):
        records=list(self.soil_records())
        for d in [dict(records[0],ph=8.1),dict(records[0],rh_pct=5),
                  dict(records[0],raw_words=[0]*6),dict(records[0],modbus_id=0),
                  dict(records[0],profile_verified="true"),dict(records[3],moisture_pct=0),
                  dict(GOOD,soil_temp_c=0)]:
            self.assertEqual(self.call(d)[0],400)

    def test_soil_request(self):
        for i,state in [(0,"received"),(3,"sensor_error")]:
            pending=json.loads(self.call({},path=server.REQUEST)[1])
            poll=json.loads(self.call({"gateway_id":"gw-01"},path=server.POLL)[1])
            self.assertEqual(poll["request_id"],pending["request_id"])
            record=list(self.soil_records())[i]
            record.update(request_id=poll["request_id"])
            self.assertEqual(self.call(record)[0],201)
            job=json.loads(self.call()[1])["live"]["request"]
            self.assertEqual(job["state"],state)
            self.assertEqual(job["sensor"],"SOIL7")
            self.assertEqual(job["probe_status"],record["probe_status"])

    def test_portable_settings(self):
        base=self.path.parent
        (base/"GatewayPacket").mkdir()
        key=server.get_key(base/"data")
        for ip in ("192.168.1.196","172.20.10.2"):
            server.configure(base,ip,8000,key)
            sd=json.loads((base/"SD_SETUP/config/server.json").read_text())
            self.assertEqual(sd,{"host":ip,"port":8000,"key":key})
            self.assertIn(key,(base/"GatewayPacket/ServerConfig.h").read_text())
            self.assertEqual(server.get_key(base/"data"),key)


if __name__ == "__main__":
    unittest.main(verbosity=2)

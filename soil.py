"""Shared SOIL7 validation and isolated demo sample builder."""
import math
import secrets

MEASURES = ("soil_temp_c", "moisture_pct", "ec_us_cm", "ph", "n_mg_kg", "p_mg_kg", "k_mg_kg")
EXTRA = ("profile", "profile_verified", "probe_status", "modbus_exception",
         "modbus_id", "modbus_fn", "baud", "raw_words")
PROFILES = ("block","split","block100")
ERRORS = ("no_reply","crc","frame","exception","range","uart")


def decoded(words, profile):
    m, t, ec, ph, n, p, k = words
    signed = t if t < 32768 else t-65536
    return (signed/10, m/10, ec, ph/(10 if profile=="block" else 100), n, p, k)


def valid_soil(d):
    if "temp_c" in d or "rh_pct" in d or not set(MEASURES+EXTRA).issubset(d):
        return False
    if d["profile"] not in PROFILES or type(d["profile_verified"]) is not bool:
        return False
    for field, lo, hi in (("baud",1200,115200),("modbus_id",1,247),("modbus_fn",3,4),("modbus_exception",0,255)):
        if type(d[field]) is not int or not lo<=d[field]<=hi:
            return False
    state=d["probe_status"]
    if state not in ("ok",)+ERRORS or (state=="ok") != d["sensor_ok"]:
        return False
    if state!="exception" and d["modbus_exception"]:
        return False
    if state!="ok" and any(d[k] is not None for k in MEASURES):
        return False
    raw=d["raw_words"]
    if state not in ("ok","range"):
        return raw is None
    if type(raw) is not list or len(raw)!=7 or any(type(w) is not int or not 0<=w<=65535 for w in raw):
        return False
    values=decoded(raw,d["profile"])
    t,m,e,h,n,p,k=values
    plausible=(-40<=t<=80 and m<=100 and e<=20000 and 3<=h<=9 and max(n,p,k)<=1999)
    if state=="range":
        return not plausible
    return plausible and all(type(d[key]) in (int,float) and d[key]==v for key,v in zip(MEASURES,values))


def simulated(seq, kind, stamp):
    words=[round(423+34*math.sin(seq/4)), round(264+13*math.sin(seq/6)), 832+seq%32,
           66+int(2*math.cos(seq/7)), 63+seq%4, 27+seq%3, 141+seq%7]
    return dict(reading_id=secrets.token_hex(16), gateway_id="gw-01", node_id="node-01",
                sensor="SOIL7",sensor_ok=True,led_on=False,node_boot=1,sequence=seq,
                received_at_utc=stamp,rssi_dbm=-76+seq%6,snr_db=8,trigger=kind,profile="block",
                profile_verified=False,probe_status="ok",modbus_exception=0,modbus_id=1,modbus_fn=3,
                baud=9600,raw_words=words,**dict(zip(MEASURES,decoded(words,"block"))))

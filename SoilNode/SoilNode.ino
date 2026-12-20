// WeAct ESP32-C3 Core. USB CDC On Boot must be Enabled.
void startSoil();
void runSoil();
void setup(){startSoil();}
void loop(){runSoil();}

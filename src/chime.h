// The built-in launch sound: a soft chord that opens up. Included by sound.cpp.
static Samples launchChime() {
    Samples s;
    addTone(s, 0, 220, 220, 1.3, .12);
    addTone(s, .10, 330, 330, 1.2, .10);
    addTone(s, .20, 415.3, 415.3, 1.1, .09);
    addTone(s, .34, 554.4, 554.4, 1.1, .08);
    return s;
}

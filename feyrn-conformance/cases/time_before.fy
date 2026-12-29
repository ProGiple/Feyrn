// test {"ref": "§38 Time", "out": "1969-12-31T23:59:59.999Z\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        d = DateTime.fromEpochMillis <- -1L;
        Console.log <- d.toIsoString;
    }
}

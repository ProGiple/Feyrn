// test {"ref": "§38 Time", "out": "1970-01-01T00:00:00.000Z\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        d = DateTime.fromEpochMillis <- 0L;
        Console.log <- d.toIsoString;
    }
}

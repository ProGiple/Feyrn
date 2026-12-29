// test {"ref": "§38 Time", "out": "2000-02-29T00:00:00.000Z\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        d = DateTime.fromEpochMillis <- 951782400000L;
        Console.log <- d.toIsoString;
    }
}

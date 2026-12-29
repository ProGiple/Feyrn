// test {"ref": "§38 Time", "out": "1d\n"}
import feyrn.util.*;
class Probe {
    main {
        d = Duration.ofMillis <- 86400000L;
        Console.log <- d.format;
    }
}

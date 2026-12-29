// test {"ref": "FY-038", "out": "null\n"}
import feyrn.util.*;
class Probe {
    main {
        dt: DateTime? = DateTime.parseIso <- "2026-01-02T26:00:00Z";
        if dt != null {
            Console.log <- dt.toIsoString;
        } else {
            Console.log <- "null";
        }
    }
}

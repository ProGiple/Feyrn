// test {"ref": "FY-038", "out": "2026-03-17T09:05:28.042Z\n"}
import feyrn.util.*;
class Probe {
    main {
        dt: DateTime? = DateTime.parseIso <- "2026-03-17T09:05:28.042Z";
        if dt != null {
            Console.log <- dt.toIsoString;
        } else {
            Console.log <- "null";
        }
    }
}

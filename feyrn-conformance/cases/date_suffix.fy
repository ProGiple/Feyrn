// test {"ref": "FY-038", "out": "null\n"}
import feyrn.util.*;
class Probe {
    main {
        dt: DateTime? = DateTime.parseIso <- "2026-01-01T13:07:01abc";
        if dt != null {
            Console.log <- dt.toIsoString;
        } else {
            Console.log <- "null";
        }
    }
}

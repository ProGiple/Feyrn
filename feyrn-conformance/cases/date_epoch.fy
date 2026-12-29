// test {"ref": "FY-038", "out": "1970-01-01T00:00:00.000Z\n"}
import feyrn.util.*;
class Probe {
    main {
        dt: DateTime? = DateTime.parseIso <- "1970-01-01T00:00:00Z";
        if dt != null {
            Console.log <- dt.toIsoString;
        } else {
            Console.log <- "null";
        }
    }
}

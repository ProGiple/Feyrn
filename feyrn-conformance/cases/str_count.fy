// test {"ref": "§38 StringUtil", "out": "2\n"}
class Probe {
    main {
        Console.log <- StringUtil.countOccurrences <- "abcabc", "ab";
    }
}

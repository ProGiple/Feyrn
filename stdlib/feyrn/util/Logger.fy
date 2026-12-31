namespace feyrn.util;

import feyrn.core.Console;

/// Severity levels for `feyrn.util.Logger`.
*no-gc
public enum LogLevel {
    TRACE;
    DEBUG;
    INFO;
    WARN;
    ERROR;
    OFF;
}

/// Lightweight structured logger shared across Feyrn frameworks (`Fest`, `Dimidium`, `DimidiumData`, etc.).
public class Logger {
    private class-manage field globalLevel: int = 2;
    private field name: string = "root";
    private field localLevel: int = -1;

    private class-manage levelOrd (int) {
        -arg level: LogLevel;
        return when level {
            LogLevel.TRACE => 0;
            LogLevel.DEBUG => 1;
            LogLevel.INFO => 2;
            LogLevel.WARN => 3;
            LogLevel.ERROR => 4;
            LogLevel.OFF => 5;
            other => 2;
        };
    }

    private class-manage levelTag (string) {
        -arg level: LogLevel;
        return when level {
            LogLevel.TRACE => "TRACE";
            LogLevel.DEBUG => "DEBUG";
            LogLevel.INFO => "INFO";
            LogLevel.WARN => "WARN";
            LogLevel.ERROR => "ERROR";
            other => "OFF";
        };
    }

    constructor {
        -arg name: string = "root";
        this.name = name;
        this.localLevel = -1;
    }

    public class-manage get (Logger) {
        -arg name: string;
        return new Logger <- name;
    }

    public class-manage setGlobalLevel {
        -arg level: LogLevel;
        Logger.globalLevel = Logger.levelOrd <- level;
    }

    public setLevel (this) {
        -arg level: LogLevel;
        this.localLevel = Logger.levelOrd <- level;
        return this;
    }

    public isEnabled (bool) {
        -arg level: LogLevel;
        ord = Logger.levelOrd <- level;
        threshold = Logger.globalLevel;
        if this.localLevel >= 0 => threshold = this.localLevel;
        return ord >= threshold && ord < 5;
    }

    private emit {
        -arg level: LogLevel;
        -arg msg: string;
        if !(isEnabled <- level) => return;
        tag = Logger.levelTag <- level;
        line = "[$[tag]] [$[this.name]] $[msg]";
        if (Logger.levelOrd <- level) >= 3 {
            Console.log <- line;
        } else {
            Console.log <- line;
        }
    }

    public trace { -arg msg: string; emit <- LogLevel.TRACE, msg; }
    public debug { -arg msg: string; emit <- LogLevel.DEBUG, msg; }
    public info { -arg msg: string; emit <- LogLevel.INFO, msg; }
    public warn { -arg msg: string; emit <- LogLevel.WARN, msg; }
    public error { -arg msg: string; emit <- LogLevel.ERROR, msg; }
}

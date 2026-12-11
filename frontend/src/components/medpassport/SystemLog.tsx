import { useEffect, useRef, useState } from "react";
import { Terminal, X } from "lucide-react";

export type LogEntry = { ts: string; msg: string };

export const SystemLog = ({ entries }: { entries: LogEntry[] }) => {
  const [open, setOpen] = useState(false);
  const scrollRef = useRef<HTMLDivElement>(null);

  useEffect(() => {
    if (open && scrollRef.current) {
      scrollRef.current.scrollTop = scrollRef.current.scrollHeight;
    }
  }, [entries, open]);

  return (
    <div className="fixed bottom-4 right-4 z-50">
      {open ? (
        <div className="w-[320px] sm:w-[380px] rounded-xl border border-white/10 bg-slate-950/90 backdrop-blur shadow-2xl animate-slide-up-fade">
          <div className="flex items-center justify-between px-3 py-2 border-b border-white/10">
            <div className="flex items-center gap-2 text-xs font-semibold text-emerald-400 terminal">
              <Terminal className="h-3.5 w-3.5" /> system.log
            </div>
            <button
              onClick={() => setOpen(false)}
              className="text-white/60 hover:text-white press"
              aria-label="Close logs"
            >
              <X className="h-3.5 w-3.5" />
            </button>
          </div>
          <div
            ref={scrollRef}
            className="terminal text-[11px] leading-relaxed text-emerald-300 px-3 py-2 max-h-56 overflow-y-auto"
          >
            {entries.length === 0 ? (
              <div className="text-emerald-500/60">[idle] awaiting events…</div>
            ) : (
              entries.map((e, i) => (
                <div key={i}>
                  <span className="text-emerald-500/60">[{e.ts}]</span> {e.msg}
                </div>
              ))
            )}
            <span className="inline-block w-2 h-3 bg-emerald-400 animate-blink align-middle ml-1" />
          </div>
        </div>
      ) : (
        <button
          onClick={() => setOpen(true)}
          className="flex items-center gap-1.5 rounded-full bg-slate-950/85 text-emerald-400 px-3 py-2 text-xs font-semibold terminal border border-white/10 shadow-lg press hover:bg-slate-900"
        >
          <Terminal className="h-3.5 w-3.5" /> Logs
          {entries.length > 0 && (
            <span className="ml-1 inline-flex items-center justify-center min-w-[18px] h-[18px] rounded-full bg-emerald-500 text-slate-950 text-[10px]">
              {entries.length}
            </span>
          )}
        </button>
      )}
    </div>
  );
};
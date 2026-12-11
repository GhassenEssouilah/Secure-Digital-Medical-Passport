import { Cpu, ArrowRight, Server } from "lucide-react";
import { cn } from "@/lib/utils";

type Props = {
  total: number;
  filled: number;
  status: "waiting" | "receiving" | "verifying" | "done";
  statusText?: string;
};

/**
 * Visualizes data flow: STM32 device --> server.
 * Shows N progress dots filling as digits arrive from hardware.
 */
export const HardwareInputCard = ({ total, filled, status, statusText }: Props) => {
  return (
    <div className="space-y-5">
      {/* Data flow line */}
      <div className="flex items-center justify-between gap-3">
        <div className="flex flex-col items-center gap-1">
          <div className="flex h-12 w-12 items-center justify-center rounded-xl bg-primary/10 text-primary border border-primary/20">
            <Cpu className="h-6 w-6" />
          </div>
          <span className="text-[10px] font-bold text-muted-foreground tracking-wider">STM32</span>
        </div>

        <div className="relative flex-1 h-8">
          <svg className="absolute inset-0 w-full h-full" preserveAspectRatio="none" viewBox="0 0 100 32">
            <line x1="0" y1="16" x2="100" y2="16" stroke="hsl(var(--border))" strokeWidth="1" strokeDasharray="3 3" />
            <line
              x1="0"
              y1="16"
              x2="100"
              y2="16"
              stroke="hsl(var(--accent))"
              strokeWidth="1.5"
              strokeDasharray="6 6"
              className="animate-dash-flow"
              opacity={status === "waiting" ? "0.3" : "1"}
            />
          </svg>
          <div className="absolute inset-0 flex items-center justify-center">
            <ArrowRight className="h-4 w-4 text-accent bg-background rounded-full p-0.5" />
          </div>
        </div>

        <div className="flex flex-col items-center gap-1">
          <div className="flex h-12 w-12 items-center justify-center rounded-xl bg-accent/10 text-accent border border-accent/20">
            <Server className="h-6 w-6" />
          </div>
          <span className="text-[10px] font-bold text-muted-foreground tracking-wider">SERVER</span>
        </div>
      </div>

      {/* Digit dots */}
      <div className="flex items-center justify-center gap-3">
        {Array.from({ length: total }).map((_, i) => {
          const on = i < filled;
          return (
            <div
              key={i}
              className={cn(
                "h-4 w-4 rounded-full border-2 transition-all",
                on
                  ? "bg-primary border-primary animate-pop shadow-[0_0_0_4px_hsl(var(--primary)/0.15)]"
                  : "border-muted-foreground/30 bg-transparent",
              )}
            />
          );
        })}
      </div>

      {/* Live status line */}
      <div className="flex items-center justify-center gap-2 text-xs font-mono text-muted-foreground">
        {status === "waiting" && (
          <>
            <span>⌨️ Waiting for input</span>
            <span className="inline-block w-1.5 h-3 bg-primary animate-blink" />
          </>
        )}
        {status === "receiving" && <span className="text-primary font-semibold">{statusText ?? "● receiving…"}</span>}
        {status === "verifying" && (
          <>
            <svg className="animate-spin h-3.5 w-3.5 text-accent" viewBox="0 0 24 24" fill="none">
              <circle cx="12" cy="12" r="10" stroke="currentColor" strokeWidth="3" opacity="0.25" />
              <path d="M22 12a10 10 0 0 0-10-10" stroke="currentColor" strokeWidth="3" strokeLinecap="round" />
            </svg>
            <span className="text-accent font-semibold">{statusText ?? "Verifying with server…"}</span>
          </>
        )}
        {status === "done" && <span className="text-success font-semibold">✔ {statusText ?? "Received"}</span>}
      </div>
    </div>
  );
};
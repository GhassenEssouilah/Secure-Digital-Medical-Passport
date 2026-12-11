import { Check } from "lucide-react";
import { cn } from "@/lib/utils";

export type StepKey = "card" | "pin" | "otp" | "access";

const STEPS: { key: StepKey; label: string }[] = [
  { key: "card", label: "Card" },
  { key: "pin", label: "PIN" },
  { key: "otp", label: "OTP" },
  { key: "access", label: "Access" },
];

export const StepperHeader = ({ current }: { current: StepKey }) => {
  const currentIdx = STEPS.findIndex((s) => s.key === current);
  return (
    <div className="flex items-center justify-between gap-2 w-full">
      {STEPS.map((s, i) => {
        const done = i < currentIdx;
        const active = i === currentIdx;
        return (
          <div key={s.key} className="flex items-center gap-2 flex-1">
            <div
              className={cn(
                "flex h-8 w-8 items-center justify-center rounded-full text-xs font-bold transition-colors",
                done && "bg-success text-success-foreground",
                active && "bg-primary text-primary-foreground ring-4 ring-primary/15",
                !done && !active && "bg-muted text-muted-foreground",
              )}
            >
              {done ? <Check className="h-4 w-4" /> : i + 1}
            </div>
            <span
              className={cn(
                "text-xs font-semibold",
                done ? "text-success" : active ? "text-foreground" : "text-muted-foreground",
              )}
            >
              {s.label}
            </span>
            {i < STEPS.length - 1 && (
              <div className={cn("flex-1 h-px mx-1", done ? "bg-success" : "bg-border")} />
            )}
          </div>
        );
      })}
    </div>
  );
};

import { Lock, ShieldCheck, RotateCw, KeyRound } from "lucide-react";
import { cn } from "@/lib/utils";

const items = [
  { icon: Lock, label: "AES-128-CBC" },
  { icon: ShieldCheck, label: "SHA-256" },
  { icon: RotateCw, label: "Challenge-Response" },
  { icon: KeyRound, label: "2FA" },
];

export const SecurityBadges = ({ active }: { active: boolean }) => (
  <div className="flex flex-wrap items-center justify-center gap-2">
    {items.map(({ icon: Icon, label }, i) => (
      <span
        key={label}
        style={active ? { animationDelay: `${i * 120}ms` } : undefined}
        className={cn(
          "inline-flex items-center gap-1.5 rounded-full border px-2.5 py-1 text-[11px] font-semibold transition-all",
          active
            ? "border-accent/40 bg-accent/10 text-accent shadow-[0_0_0_3px_hsl(var(--accent)/0.08)] animate-pop"
            : "border-border bg-muted text-muted-foreground",
        )}
      >
        <Icon className="h-3 w-3" />
        {label}
      </span>
    ))}
  </div>
);

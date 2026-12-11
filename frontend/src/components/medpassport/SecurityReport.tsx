import { useState } from "react";
import { ChevronDown, ChevronUp, ShieldCheck } from "lucide-react";

const items = [
  { label: "AES-128-CBC payload encryption (STM32 -> Flask)", status: "Verified" },
  { label: "SHA-256 integrity hash (UID+PIN+OTP+R)", status: "Verified" },
  { label: "Challenge-Response nonce anti-replay", status: "Active" },
  { label: "Email OTP 2FA + PIN verification", status: "Complete" },
  { label: "Signed short-lived web session token", status: "Active" },
];

export const SecurityReport = () => {
  const [open, setOpen] = useState(false);
  return (
    <div className="rounded-2xl bg-slate-950 border border-white/10 overflow-hidden shadow-card">
      <button
        onClick={() => setOpen((o) => !o)}
        className="w-full flex items-center justify-between px-5 py-3.5 text-emerald-400 terminal text-sm font-semibold press"
      >
        <span className="flex items-center gap-2">
          <ShieldCheck className="h-4 w-4" /> Session Security Summary
        </span>
        {open ? <ChevronUp className="h-4 w-4" /> : <ChevronDown className="h-4 w-4" />}
      </button>
      {open && (
        <div className="px-5 pb-4 terminal text-[12px] text-emerald-300 space-y-1 animate-slide-up-fade">
          {items.map((it, i) => {
            const last = i === items.length - 1;
            return (
              <div key={it.label} className="flex">
                <span className="text-emerald-500/70 w-5">{last ? "└─" : "├─"}</span>
                <span className="flex-1">{it.label}</span>
                <span className="text-emerald-400">✔ {it.status}</span>
              </div>
            );
          })}
        </div>
      )}
    </div>
  );
};

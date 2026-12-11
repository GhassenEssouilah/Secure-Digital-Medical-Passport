import { ShieldCheck } from "lucide-react";

export const ShieldPulse = ({ rotating = false }: { rotating?: boolean }) => (
  <div className="flex items-center justify-center">
    <div className="relative h-32 w-32 flex items-center justify-center">
      <div className="absolute inset-0 rounded-full bg-primary/10 blur-2xl" />
      {rotating && (
        <>
          <span
            className="absolute inset-0 rounded-full border-2 border-dashed border-primary/40 animate-spin-slow"
            aria-hidden
          />
          <span
            className="absolute inset-2 rounded-full border border-accent/30"
            aria-hidden
          />
        </>
      )}
      <div className="relative flex h-24 w-24 items-center justify-center rounded-3xl bg-primary text-primary-foreground shadow-card animate-pulse-soft">
        <ShieldCheck className="h-12 w-12" strokeWidth={2.2} />
      </div>
    </div>
  </div>
);

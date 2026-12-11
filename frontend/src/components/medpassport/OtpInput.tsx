import { useEffect, useRef, useState } from "react";
import { cn } from "@/lib/utils";

interface OtpInputProps {
  length?: number;
  onChange: (value: string) => void;
  shake: boolean;
  value: string;
}

export const OtpInput = ({ length = 6, onChange, shake, value }: OtpInputProps) => {
  const refs = useRef<Array<HTMLInputElement | null>>([]);
  const [vals, setVals] = useState<string[]>(Array(length).fill(""));

  useEffect(() => {
    if (value === "") setVals(Array(length).fill(""));
  }, [value, length]);

  const handle = (i: number, v: string) => {
    const ch = v.replace(/\D/g, "").slice(-1);
    const next = [...vals];
    next[i] = ch;
    setVals(next);
    onChange(next.join(""));
    if (ch && i < length - 1) refs.current[i + 1]?.focus();
  };

  const handleKey = (i: number, e: React.KeyboardEvent<HTMLInputElement>) => {
    if (e.key === "Backspace" && !vals[i] && i > 0) refs.current[i - 1]?.focus();
  };

  return (
    <div className={cn("flex items-center justify-center gap-2", shake && "animate-shake")}>
      {Array.from({ length }).map((_, i) => (
        <input
          key={i}
          ref={(el) => (refs.current[i] = el)}
          inputMode="numeric"
          maxLength={1}
          value={vals[i]}
          onChange={(e) => handle(i, e.target.value)}
          onKeyDown={(e) => handleKey(i, e)}
          className="h-14 w-12 rounded-xl border-2 border-border bg-background text-center text-xl font-bold text-foreground focus:border-primary focus:outline-none focus:ring-4 focus:ring-primary/15 transition"
        />
      ))}
    </div>
  );
};

import { useState } from "react";
import { Delete } from "lucide-react";
import { cn } from "@/lib/utils";
import { Button } from "@/components/ui/button";

interface PinPadProps {
  onConfirm: (pin: string) => void;
  shake: boolean;
}

export const PinPad = ({ onConfirm, shake }: PinPadProps) => {
  const [pin, setPin] = useState("");

  const press = (digit: string) => {
    if (pin.length >= 4) return;
    setPin((p) => p + digit);
  };
  const back = () => setPin((p) => p.slice(0, -1));

  // clear on shake reset
  const handleConfirm = () => {
    onConfirm(pin);
    setPin("");
  };

  return (
    <div className="flex flex-col items-center gap-6">
      <div className={cn("flex items-center gap-4", shake && "animate-shake")}>
        {[0, 1, 2, 3].map((i) => (
          <div
            key={i}
            className={cn(
              "h-4 w-4 rounded-full border-2 transition-colors",
              i < pin.length
                ? "bg-primary border-primary animate-pop"
                : "bg-transparent border-border",
            )}
          />
        ))}
      </div>

      <div className="grid grid-cols-3 gap-3 w-full max-w-[280px]">
        {["1", "2", "3", "4", "5", "6", "7", "8", "9"].map((d) => (
          <button
            key={d}
            type="button"
            onClick={() => press(d)}
            className="h-14 rounded-xl bg-muted text-xl font-semibold text-foreground hover:bg-secondary press"
          >
            {d}
          </button>
        ))}
        <div />
        <button
          type="button"
          onClick={() => press("0")}
          className="h-14 rounded-xl bg-muted text-xl font-semibold text-foreground hover:bg-secondary press"
        >
          0
        </button>
        <button
          type="button"
          onClick={back}
          className="h-14 rounded-xl bg-muted text-muted-foreground hover:bg-secondary press flex items-center justify-center"
          aria-label="Backspace"
        >
          <Delete className="h-5 w-5" />
        </button>
      </div>

      <Button
        type="button"
        disabled={pin.length !== 4}
        onClick={handleConfirm}
        className="w-full h-12 press"
      >
        Confirm
      </Button>
    </div>
  );
};

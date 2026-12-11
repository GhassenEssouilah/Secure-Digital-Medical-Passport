import { CreditCard } from "lucide-react";
import { SonarRings } from "./SonarRings";

type RfidScannerProps = {
  onSimulate?: () => void;
  showDemoButton?: boolean;
  statusText?: string;
};

export const RfidScanner = ({
  onSimulate,
  showDemoButton = true,
  statusText = "Please present your medical card to the reader",
}: RfidScannerProps) => (
  <div className="animate-slide-up-fade flex flex-col items-center gap-4 mt-2">
    <div className="relative h-40 w-40 flex items-center justify-center">
      <SonarRings />
      <div className="relative flex h-20 w-20 items-center justify-center rounded-2xl bg-accent/10 text-accent animate-float">
        <CreditCard className="h-10 w-10" strokeWidth={2.2} />
      </div>
    </div>
    <div className="text-center">
      <p className="font-bold text-foreground">Waiting for RFID Card…</p>
      <p className="text-xs text-muted-foreground mt-1">{statusText}</p>
    </div>
    {showDemoButton && onSimulate ? (
      <button
        type="button"
        onClick={onSimulate}
        className="text-xs text-primary font-semibold underline-offset-4 hover:underline press"
      >
        Simulate scan (demo)
      </button>
    ) : null}
  </div>
);

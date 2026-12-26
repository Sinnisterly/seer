// The two switches the class list and "Find by shape" share.
import { Switch } from "../ui/controls";

export interface ShapeFilters { hideEmpty: boolean; liveOnly: boolean; liveNote: string }
export const defaultFilters: ShapeFilters = { hideEmpty: true, liveOnly: false, liveNote: "" };

export function ShapeSwitches({ value, onChange }: { value: ShapeFilters; onChange: (v: ShapeFilters) => void }) {
  const item = (label: string, checked: boolean, set: (v: boolean) => void, disabled?: boolean) => (
    <label className="row" style={{ gap: 6 }}>
      <Switch label={label} checked={checked} onChange={set} disabled={disabled} />
      <span>{label}</span>
    </label>
  );
  return (
    <div className="row wrap" style={{ gap: 16 }}>
      {item("Hide empty classes", value.hideEmpty, (hideEmpty) => onChange({ ...value, hideEmpty }))}
      {item("Only classes in use right now", value.liveOnly && !value.liveNote, (liveOnly) => onChange({ ...value, liveOnly }), !!value.liveNote)}
      {value.liveNote && <span className="faint" role="status">{value.liveNote}</span>}
    </div>
  );
}

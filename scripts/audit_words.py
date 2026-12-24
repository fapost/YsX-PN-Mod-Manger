"""Audit resolved MOD catalogues against a pair of FCV font files."""
import argparse
import json
import sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'sdk/python'))
from ysx_content_sdk import font_metrics, words


def audit(packages, owner, locale, ui, message, limits=None, samples=None):
    catalogue = words.resolve(packages, owner, locale)
    fonts = dict(ui=font_metrics.advances(ui), message=font_metrics.advances(message))
    rows = font_metrics.inspect(catalogue, fonts, limits, samples)
    return dict(owner=owner, locale=locale, keys=len(catalogue), lines=len(rows),
                missing=sum(bool(row['missing']) for row in rows),
                overflow=sum(row['overflow'] is True for row in rows),
                unbounded=sum(row['limit'] is None for row in rows),
                incomplete=sum(not row['complete'] for row in rows),
                controls=sum(bool(row['controls']) for row in rows), rows=rows)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('owner')
    p.add_argument('locale')
    p.add_argument('ui',type=Path)
    p.add_argument('message',type=Path)
    p.add_argument('packages',type=Path,nargs='+',help='enabled package directories including owner')
    p.add_argument('--samples',type=Path,help='JSON: word keys to lists of literal values in control order')
    p.add_argument('--strict',action='store_true',help='also fail on unresolved controls or absent limits')
    p.add_argument('--limits',type=Path,help='JSON object mapping ui, message or word keys to native advances')
    args=p.parse_args()
    packages={folder.name:folder for folder in args.packages}
    if len(packages)!=len(args.packages):
        p.error('duplicate package id')
    limits=json.loads(args.limits.read_text('utf-8-sig')) if args.limits else None
    samples=json.loads(args.samples.read_text('utf-8-sig')) if args.samples else None
    report=audit(packages,args.owner,args.locale,args.ui,args.message,limits,samples)
    print(json.dumps(report,ensure_ascii=False,indent=2))
    uncertain=report['incomplete'] or report['unbounded']
    sys.exit(int(bool(report['missing'] or report['overflow'] or (args.strict and uncertain))))

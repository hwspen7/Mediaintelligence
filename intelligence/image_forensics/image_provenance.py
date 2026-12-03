"""Offline C2PA verification under a separately approved local trust bundle.

A trusted signature authenticates the manifest and its binding, not the
truth of every claim or the absence of AI processing.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
from intelligence.perceptual_quality.quality_reference_review import digest,require

def summarize(data):
    require(isinstance(data,dict),"Invalid C2PA report")
    state=data.get("validation_state")
    active=data.get("active_manifest")
    manifests=data.get("manifests",{})
    present=isinstance(active,str) and active in manifests
    trusted=present and state=="Trusted"
    if not present:status="manifest_not_established"
    elif trusted:status="trusted_manifest"
    elif state=="Valid":status="valid_not_trusted"
    else:status="unverified_or_invalid"
    return {"status":status,"sdk_validation_state":state,"active_manifest":active,
        "trusted_manifest":trusted,"claims_independently_true":False,
        "ai_origin_proven":False,"human_origin_proven":False,"mutation_authorized":False}

def verify(source,anchors,expected):
    import c2pa
    require(anchors.stat().st_size<=4*1024**2 and digest(anchors)==expected,"Trust bundle identity")
    pem=anchors.read_text(encoding="utf-8")
    require("-----BEGIN CERTIFICATE-----" in pem and "PRIVATE KEY" not in pem,"Public certificate bundle required")
    sha=digest(source)
    # Explicitly prohibit fetching remote manifests and OCSP. The SDK
    # verifies locally available signatures against the chosen trust anchors.
    settings=c2pa.Settings.from_dict({"verify":{"verify_after_reading":True,"verify_cert_anchors":True,
        "verify_timestamp_trust":True,"remote_manifest_fetch":False,"ocsp_fetch":False},
        "trust":{"trust_anchors":pem}})
    with c2pa.Context(settings) as ctx:
        try:
            with c2pa.Reader(str(source),context=ctx) as reader:
                raw=reader.json()
                require(len(raw.encode("utf-8"))<=16*1024**2,"Manifest report budget")
                data=json.loads(raw);result=summarize(data);result["manifest"]=data
        except Exception as exc:
            # Do not map arbitrary parse failures to 'no manifest'.
            result={"status":"not_verified","error":str(exc)[:2048],"trusted_manifest":False,
                "claims_independently_true":False,"ai_origin_proven":False,"human_origin_proven":False,"mutation_authorized":False}
    require(digest(source)==sha and digest(anchors)==expected,"Provenance input changed")
    result.update(source_sha256=sha,trust_bundle_sha256=expected,network_verification_enabled=False,review_only=True)
    return result

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","anchors","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--source-sha256",required=True);p.add_argument("--anchors-sha256",required=True)
    p.add_argument("--trusted-images",action="store_true",required=True)
    a=p.parse_args();require(not a.output.exists() and digest(a.source)==a.source_sha256,"Source identity")
    result=verify(a.source,a.anchors,a.anchors_sha256)
    require(result["source_sha256"]==a.source_sha256,"Source changed")
    with a.output.open("x",encoding="utf-8") as f:json.dump(result,f,indent=2,allow_nan=False)
    print(json.dumps({"status":result["status"],"trusted_manifest":result["trusted_manifest"]}))
if __name__=="__main__":main()
